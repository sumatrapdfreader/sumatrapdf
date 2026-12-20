/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "gui/Dpi.h"
#include "base/Pixmap.h"
#include "base/AutoWin.h"
#include "base/Win.h"

#include "gui/UIModels.h"

#include "gui/Layout.h"
#include "gui/win/WinGui.h"

#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/GuiColors.h"
#include "gui/VirtHost.h"
#include "Theme.h"
#include "TipLink.h"
#include "gui/VirtCtrl.h"

//--- VirtCtrl

VirtButton* NewThemedButton(HWND hwndForDpi, Str text, PlatformFont* font, bool isDefault) {
    DpiScope dpiScope(hwndForDpi);
    auto* b = new VirtButton(text, font);
    b->SetIsDefault(isDefault);
    b->textPadding = DpiScaledInsets(5, 12);
    return b;
}

constexpr int kStyledBtnHoverShift = 14;
// a black fill moved by 14 is still black; hover has to read as a lighter gray
constexpr int kFilledDarkHoverShift = 48;

// the colors of `style` in the current gui palette
void SetVirtButtonStyle(VirtButton* b, VirtButtonStyle style) {
    GuiColorsInitIfNeeded();
    Color colTxt = gColsWin[kColWinText];
    Color colBg = gColsWin[kColWinBg];
    Color fg = colTxt;
    Color bg = colBg;
    Color border = kColorTransparent;
    bool win11 = gColBtnAccentFill != kColorUnset;
    bool lightBg = IsLightColor(colBg);
    Color white = MkRgb(255, 255, 255);
    Color black = MkRgb(0, 0, 0);
    Color hover = kColorUnset;
    switch (style) {
        case VirtButtonStyle::Filled:
            fg = colBg;
            bg = colTxt;
            if (win11) {
                fg = gColBtnAccentText;
                bg = gColBtnAccentFill;
                hover = BlendOver(bg, colBg, 0xe6);
            }
            border = bg;
            break;
        case VirtButtonStyle::Outline:
            border = gColsLine[kColLineFg];
            if (gColBtnControlFill != kColorUnset) {
                bg = gColBtnControlFill;
                border = lightBg ? BlendOver(black, bg, 0x0f) : BlendOver(white, bg, 0x12);
                hover = lightBg ? BlendOver(MkGray(0xf9), colBg, 0x80) : BlendOver(white, colBg, 0x15);
            }
            break;
        case VirtButtonStyle::Ghost:
            // full text color: a muted label is indistinguishable from the
            // disabled one once that is lifted off the background (#6478)
            if (win11) {
                hover = BlendOver(lightBg ? black : white, colBg, lightBg ? 0x09 : 0x0f);
            }
            break;
    }
    b->SetColor(kColBtnText, fg);
    b->SetColor(kColBtnBg, bg);
    if (hover == kColorUnset) {
        int hoverShift = kStyledBtnHoverShift;
        if (style == VirtButtonStyle::Filled && !IsLightColor(bg)) {
            hoverShift = kFilledDarkHoverShift;
        }
        hover = AccentColor(bg, hoverShift);
    }
    b->SetColor(kColBtnBgHover, hover);
    b->SetColor(kColBtnBorder, border);
}

static Kind kindVirtCtrl = "virtCtrl";

VirtCtrl::VirtCtrl() {
    kind = kindVirtCtrl;
    GuiColorsInitIfNeeded();
}

VirtCtrl::~VirtCtrl() {
    if (root) {
        root->OnWndDestroyed(this);
    }
    RemoveAllChildren(true);
    str::Free(tooltip);
    free(colors);
}

Color VirtCtrl::GetColor(int idx) const {
    if (idx < 0 || idx >= nColors) {
        ReportIf(true);
        return kColorUnset;
    }
    return GetCol(colorDefaults, colors, idx);
}

// the override array is allocated on the first SetColor(), so the common case
// of a control that paints in its class's colors costs nothing
void VirtCtrl::SetColor(int idx, Color col) {
    if (idx < 0 || idx >= nColors) {
        ReportIf(true);
        return;
    }
    if (!colors) {
        colors = AllocArray<Color>(nColors);
        for (int i = 0; i < nColors; i++) {
            colors[i] = kColorUnset;
        }
    }
    colors[idx] = col;
}

void VirtCtrl::SetTooltip(Str s) {
    str::ReplaceWithCopy(&tooltip, s);
}

int VirtCtrl::LayoutChildCount() {
    return len(children);
}

ILayout* VirtCtrl::LayoutChildAt(int idx) {
    return children[idx];
}

VirtCtrl* VirtCtrl::AsVirtCtrl() {
    return this;
}

void CollectVirtCtrls(ILayout* root, Vec<VirtCtrl*>& out) {
    if (!root) {
        return;
    }
    VirtCtrl* w = root->AsVirtCtrl();
    if (w) {
        // its children come with it: it paints and hit-tests them itself
        VecAppend(out, w);
        return;
    }
    int n = root->LayoutChildCount();
    for (int i = 0; i < n; i++) {
        CollectVirtCtrls(root->LayoutChildAt(i), out);
    }
}

bool IsVirtCtrlOfKind(VirtCtrl* w, Kind k) {
    return w && w->kind == k;
}

// ILayout: the containers in Layout.h hand us an absolute (HWND client) rect,
// and a parent is always laid out before its children, so we can rebase it into
// the parent-relative form the paint / hit-test walks expect
void VirtCtrl::SetBounds(Rect r) {
    lastBounds = r;
    Point po{0, 0};
    if (parent) {
        po = parent->ChildOriginInWindow();
    } else if (root) {
        po = root->bounds.TL();
    }
    bounds = {r.x - po.x, r.y - po.y, r.dx, r.dy};
}

Size VirtCtrl::Layout(Constraints bc) {
    Size sz = GetIdealSize();
    return bc.Constrain(sz);
}

int VirtCtrl::MinIntrinsicHeight(int) {
    return GetIdealSize().dy;
}

int VirtCtrl::MinIntrinsicWidth(int) {
    return GetIdealSize().dx;
}

Size VirtCtrl::GetIdealSize() {
    return {bounds.dx, bounds.dy};
}

void VirtCtrl::Paint(VirtPaintCtx&) {}

// origin is the window position of our parent's content origin (already
// adjusted for the parent's scroll offset)
void VirtCtrl::PaintTree(Gfx* gfx, Point origin, Rect clip) {
    if (visibility != Visibility::Visible) {
        return;
    }
    Rect b = bounds;
    b.Offset(origin.x, origin.y);
    if (b.Intersect(clip).IsEmpty()) {
        return;
    }
    Rect content = b;
    content.SubTB(padding.top, padding.bottom);
    content.SubLR(padding.left, padding.right);

    VirtPaintCtx ctx;
    ctx.gfx = gfx;
    ctx.bounds = b;
    ctx.content = content;
    ctx.clip = clip;
    Paint(ctx);

    if (ChildCount() == 0) {
        return;
    }
    if (HasFlag(vwfClipChildren)) {
        ctx.clip = clip.Intersect(b);
        if (ctx.clip.IsEmpty()) {
            return;
        }
    }
    PaintChildren(ctx);
}

void VirtCtrl::PaintChildren(VirtPaintCtx& ctx) {
    Point origin{ctx.content.x, ctx.content.y};
    for (VirtCtrl* c : children) {
        c->PaintTree(ctx.gfx, origin, ctx.clip);
    }
}

// paints a standalone (parent-less) VirtCtrl at the position it was given by
// SetBounds(). Used for one-off "measure a string and draw it" cases
void VirtCtrl::PaintStandalone(Gfx* gfx) {
    PaintTree(gfx, {0, 0}, lastBounds);
}

bool VirtCtrl::HitTest(Point ptLocal) {
    Rect r{0, 0, bounds.dx, bounds.dy};
    return r.Contains(ptLocal);
}

// Hit-test the ILayout subtree at ptWindow. Topmost (last) child wins.
// Walks LayoutChildAt so containers like Table are included (AboutCtrl).
// vhfIncludeDisabled also matches disabled-but-visible VirtCtrls so gray
// toolbar buttons still show their tooltips.
ILayout* ElementFromPoint(ILayout* root, Point ptWindow, Point* ptLocalOut, u32 flags) {
    if (!root || root->visibility != Visibility::Visible) {
        return nullptr;
    }
    VirtCtrl* vc = root->AsVirtCtrl();
    if (vc) {
        if (!(flags & vhfIncludeDisabled) && !vc->HasFlag(vwfEnabled)) {
            return nullptr;
        }
        Rect b = vc->BoundsInWindow();
        if (!b.Contains(ptWindow)) {
            return nullptr;
        }
        for (int i = root->LayoutChildCount() - 1; i >= 0; i--) {
            ILayout* hit = ElementFromPoint(root->LayoutChildAt(i), ptWindow, ptLocalOut, flags);
            if (hit) {
                return hit;
            }
        }
        if (vc->HasFlag(vwfNoHitTest) || !vc->HitTest({ptWindow.x - b.x, ptWindow.y - b.y})) {
            return nullptr;
        }
        if (ptLocalOut) {
            *ptLocalOut = {ptWindow.x - b.x, ptWindow.y - b.y};
        }
        return root;
    }
    Rect b = root->lastBounds;
    if (!b.Contains(ptWindow)) {
        return nullptr;
    }
    for (int i = root->LayoutChildCount() - 1; i >= 0; i--) {
        ILayout* hit = ElementFromPoint(root->LayoutChildAt(i), ptWindow, ptLocalOut, flags);
        if (hit) {
            return hit;
        }
    }
    if (root->AsControl()) {
        if (ptLocalOut) {
            *ptLocalOut = {ptWindow.x - b.x, ptWindow.y - b.y};
        }
        return root;
    }
    return nullptr;
}

bool VirtCtrl::OnMouseDown(VirtMouseEvent& ev) {
    if (onMouseDown.IsValid()) {
        ev.didHandle = false;
        onMouseDown.Call(&ev);
        return ev.didHandle;
    }
    // clickable by default: swallow press so a parent does not steal the click
    return onClick.IsValid();
}

bool VirtCtrl::OnMouseUp(VirtMouseEvent& ev) {
    if (onMouseUp.IsValid()) {
        ev.didHandle = false;
        onMouseUp.Call(&ev);
        return ev.didHandle;
    }
    if (onClick.IsValid()) {
        onClick.Call(&ev);
        return true;
    }
    return false;
}

bool VirtCtrl::OnMouseMove(VirtMouseEvent& ev) {
    if (!onMouseMove.IsValid()) {
        return false;
    }
    ev.didHandle = false;
    onMouseMove.Call(&ev);
    return ev.didHandle;
}

bool VirtCtrl::OnMouseWheel(VirtMouseEvent& ev) {
    if (!onMouseWheel.IsValid()) {
        return false;
    }
    ev.didHandle = false;
    onMouseWheel.Call(&ev);
    return ev.didHandle;
}

bool VirtCtrl::OnPan(VirtMouseEvent& ev) {
    if (!onPan.IsValid()) {
        return false;
    }
    ev.didHandle = false;
    onPan.Call(&ev);
    return ev.didHandle;
}

bool VirtCtrl::OnDoubleClick(VirtMouseEvent& ev) {
    if (!onDoubleClick.IsValid()) {
        return false;
    }
    ev.didHandle = false;
    onDoubleClick.Call(&ev);
    return ev.didHandle;
}

bool VirtCtrl::OnContextMenu(VirtMouseEvent& ev) {
    if (!onContextMenu.IsValid()) {
        return false;
    }
    ev.didHandle = false;
    onContextMenu.Call(&ev);
    return ev.didHandle;
}

void VirtCtrl::OnMouseEnter() {
    if (onMouseEnter.IsValid()) {
        onMouseEnter.Call();
    }
}

void VirtCtrl::OnMouseLeave() {
    if (onMouseLeave.IsValid()) {
        onMouseLeave.Call();
    }
}

void VirtCtrl::OnCaptureLost() {
    if (onCaptureLost.IsValid()) {
        onCaptureLost.Call();
    }
}

bool VirtCtrl::OnKeyDown(VirtKeyEvent& ev) {
    if (!onKeyDown.IsValid()) {
        return false;
    }
    ev.didHandle = false;
    onKeyDown.Call(&ev);
    return ev.didHandle;
}

bool VirtCtrl::OnChar(int c) {
    if (!onChar.IsValid()) {
        return false;
    }
    VirtCharEvent ev;
    ev.w = this;
    ev.c = c;
    onChar.Call(&ev);
    return ev.didHandle;
}

bool VirtCtrl::OnSetCursor(Point ptLocal) {
    if (onSetCursor.IsValid()) {
        VirtSetCursorEvent ev;
        ev.w = this;
        ev.ptLocal = ptLocal;
        onSetCursor.Call(&ev);
        return ev.didHandle;
    }
    if (HasFlag(vwfEnabled) && cursor != CursorId::None) {
        UiSetCursor(cursor);
        return true;
    }
    return false;
}

TempStr VirtCtrl::GetTooltipTemp(Point ptLocal) {
    if (onGetTooltip.IsValid()) {
        VirtTooltipEvent ev;
        ev.w = this;
        ev.ptLocal = ptLocal;
        onGetTooltip.Call(&ev);
        return ev.tip;
    }
    if (tooltip) {
        return str::DupTemp(tooltip);
    }
    return {};
}

void VirtCtrl::AddChild(VirtCtrl* c) {
    InsertChild(c, -1);
}

void VirtCtrl::InsertChild(VirtCtrl* c, int idx) {
    if (ReportIf(!c || c->parent)) {
        return;
    }
    for (VirtCtrl* node = this; node; node = node->parent) {
        if (ReportIf(node == c)) {
            return;
        }
    }
    if (idx < 0 || idx >= len(children)) {
        idx = len(children);
    }
    if (VecInsertAt(children, idx, c)) {
        c->parent = this;
        c->SetRoot(root);
    }
}

void VirtCtrl::RemoveChild(VirtCtrl* c, bool del) {
    int idx = VecFind(children, c);
    if (idx < 0) {
        return;
    }
    VecRemoveAt(children, idx);
    c->parent = nullptr;
    if (del) {
        delete c;
        return;
    }
    if (root) {
        root->OnWndDestroyed(c);
    }
    c->SetRoot(nullptr);
}

void VirtCtrl::RemoveAllChildren(bool del) {
    // take a copy of the pointers first: ~VirtCtrl() of a child can reach back
    // into us via root->OnWndDestroyed()
    Vec<VirtCtrl*> tmp;
    for (VirtCtrl* c : children) {
        VecAppend(tmp, c);
    }
    VecClear(children);
    for (VirtCtrl* c : tmp) {
        c->parent = nullptr;
        if (del) {
            delete c;
        } else {
            if (root) {
                root->OnWndDestroyed(c);
            }
            c->SetRoot(nullptr);
        }
    }
}

int VirtCtrl::ChildCount() const {
    return len(children);
}

VirtCtrl* VirtCtrl::ChildAt(int idx) const {
    if (idx < 0 || idx >= len(children)) {
        return nullptr;
    }
    return children[idx];
}

Point VirtCtrl::OriginInWindow() {
    Point p{0, 0};
    if (parent) {
        p = parent->ChildOriginInWindow();
    } else if (root) {
        p = root->bounds.TL();
    }
    return {p.x + bounds.x, p.y + bounds.y};
}

// where children are positioned: our content origin
Point VirtCtrl::ChildOriginInWindow() {
    Point o = OriginInWindow();
    return {o.x + padding.left, o.y + padding.top};
}

Rect VirtCtrl::BoundsInWindow() {
    Point o = OriginInWindow();
    return {o.x, o.y, bounds.dx, bounds.dy};
}

Rect VirtCtrl::ContentRectInWindow() {
    Rect r = BoundsInWindow();
    r.SubTB(padding.top, padding.bottom);
    r.SubLR(padding.left, padding.right);
    return r;
}

// our bounds clipped by every clipping ancestor, so that a wnd scrolled out of
// its container doesn't invalidate (or hit-test) outside of it
Rect VirtCtrl::VisibleRectInWindow() {
    Rect r = BoundsInWindow();
    VirtCtrl* p = parent;
    while (p && !r.IsEmpty()) {
        if (p->HasFlag(vwfClipChildren)) {
            r = r.Intersect(p->BoundsInWindow());
        }
        p = p->parent;
    }
    if (root) {
        r = r.Intersect(root->bounds);
    }
    return r;
}

void VirtCtrl::Invalidate() {
    if (!root) {
        return;
    }
    root->Invalidate(VisibleRectInWindow());
}

void VirtCtrl::Invalidate(Rect rLocal) {
    if (!root) {
        return;
    }
    Point o = OriginInWindow();
    Rect r = rLocal;
    r.Offset(o.x, o.y);
    root->Invalidate(r.Intersect(VisibleRectInWindow()));
}

void VirtCtrl::RequestLayout() {
    if (root) {
        root->RequestLayout();
    }
}

void VirtCtrl::SetIsVisible(bool isVisible) {
    Visibility v = isVisible ? Visibility::Visible : Visibility::Collapse;
    if (v == visibility) {
        return;
    }
    if (!isVisible && root) {
        if (root->hovered == this) {
            root->ClearHover();
        }
        if (root->pressed == this) {
            SetFlag(vwfPressed, false);
            root->pressed = nullptr;
        }
        if (root->captured == this) {
            root->ReleaseCapture();
        }
        if (root->focused == this) {
            root->SetFocus(nullptr);
        }
    }
    // the owner re-lays out after showing / hiding; invalidate the space we
    // occupied so a hidden control doesn't stay on screen until it does
    visibility = v;
    Invalidate();
}

bool VirtCtrl::IsVisible() const {
    return visibility == Visibility::Visible;
}

void VirtCtrl::SetIsEnabled(bool isEnabled) {
    if (isEnabled == HasFlag(vwfEnabled)) {
        return;
    }
    SetFlag(vwfEnabled, isEnabled);
    if (!isEnabled && root) {
        if (root->hovered == this) {
            root->ClearHover();
        }
        if (root->pressed == this) {
            SetFlag(vwfPressed, false);
            root->pressed = nullptr;
        }
        if (root->captured == this) {
            root->ReleaseCapture();
        }
        if (root->focused == this) {
            root->SetFocus(nullptr);
        }
    }
    Invalidate();
}

bool VirtCtrl::IsEnabled() const {
    return HasFlag(vwfEnabled);
}

HWND VirtCtrl::GetHwnd() const {
    return root ? root->hwnd : nullptr;
}

bool VirtCtrl::IsHitTestable() const {
    if (visibility != Visibility::Visible) {
        return false;
    }
    return HasFlag(vwfEnabled);
}

void VirtCtrl::SetFlag(u32 f, bool on) {
    if (on) {
        flags |= f;
    } else {
        flags &= ~f;
    }
}

bool VirtCtrl::HasFlag(u32 f) const {
    return (flags & f) != 0;
}

void VirtCtrl::SetRoot(VirtRoot* r) {
    root = r;
    for (VirtCtrl* c : children) {
        c->SetRoot(r);
    }
}

//--- VirtRoot

static Vec<VirtRoot*> gLiveVirtRoots;

VirtRoot::VirtRoot(HWND hwnd) {
    this->hwnd = hwnd;
    VecAppend(gLiveVirtRoots, this);
}

VirtRoot::~VirtRoot() {
    int idx = VecFind(gLiveVirtRoots, this);
    if (idx >= 0) {
        VecRemoveAt(gLiveVirtRoots, idx);
    }
    // `tops` belong to the layout tree and can outlive us; make sure they don't
    // report their destruction to a root that is gone
    ForgetTops();
    delete owned;
    delete tooltip;
    GfxDestroyDoubleBuffer(gfxBuf);
    delete gfxBuf;
    gfxBuf = nullptr;
}

void VirtRoot::SetChild(VirtCtrl* c) {
    if (owned == c) {
        return;
    }
    delete owned;
    owned = c;
    VecReset(tops);
    HideTooltip();
    if (c) {
        c->parent = nullptr;
        c->SetRoot(this);
        VecAppend(tops, c);
    }
    DropStaleInputState();
    // the whole window is this one tree, so it can be laid out lazily, from
    // Paint(). A tree that also holds HWND controls can't: laying out would
    // move child windows in the middle of WM_PAINT
    layoutInPaint = true;
    needsLayout = true;
}

// after the tree changed: a ctrl that left it loses hover / press / focus /
// capture the usual way. Nulling the pointers alone left the HWND captured
// and the ctrl painted as hovered or pressed
void VirtRoot::DropStaleInputState() {
    if (hovered && hovered->root != this) {
        ClearHover();
    }
    if (pressed && pressed->root != this) {
        ClearPressed();
    }
    if (captured && captured->root != this) {
        ReleaseCapture();
    }
    if (focused && focused->root != this) {
        SetFocus(nullptr);
    }
}

// the tops let go of this root, unless another root took them since
void VirtRoot::ForgetTops() {
    for (VirtCtrl* w : tops) {
        if (w->root == this) {
            w->SetRoot(nullptr);
        }
    }
}

void VirtRoot::SetTops(const Vec<VirtCtrl*>& newTops) {
    ReportIf(owned);
    // a dropped top can outlive this root (e.g. a view that moved elsewhere)
    ForgetTops();
    VecReset(tops);
    HideTooltip();
    for (VirtCtrl* w : newTops) {
        w->SetRoot(this);
        VecAppend(tops, w);
    }
    DropStaleInputState();
    layoutInPaint = false;
}

void VirtRoot::SetBounds(Rect r) {
    if (bounds == r) {
        return;
    }
    bounds = r;
    needsLayout = true;
}

void VirtRoot::RequestLayout() {
    needsLayout = true;
    HwndInvalidate(hwnd);
}

void VirtRoot::LayoutIfNeeded() {
    if (!needsLayout || !owned) {
        return;
    }
    needsLayout = false;
    Constraints bc = Tight({bounds.dx, bounds.dy});
    owned->Layout(bc);
    owned->SetBounds(bounds);
}

void VirtRoot::Paint(Gfx* gfx, Rect clip) {
    if (len(tops) == 0) {
        return;
    }
    if (layoutInPaint) {
        LayoutIfNeeded();
    }
    Rect c = clip.Intersect(bounds);
    if (c.IsEmpty()) {
        return;
    }
    // painted in layout order, so a later one draws over an earlier one
    for (VirtCtrl* w : tops) {
        w->PaintTree(gfx, bounds.TL(), c);
    }
}

// virt class=<wnd> hwnd=<n> kind=<k> name=<n|-> rect=x,y,dx,dy text=<t>
static Str VirtClassTemp(HWND hwnd) {
    WCHAR buf[128];
    if (!hwnd || GetClassNameW(hwnd, buf, dimof(buf)) <= 0) {
        return {};
    }
    return ToUtf8Temp(WStr(buf));
}

static void AppendSanitized(str::Builder& out, Str s) {
    for (int i = 0; i < len(s); i++) {
        char c = s.s[i];
        if (c == '\n' || c == '\r') {
            c = ' ';
        }
        out.AppendChar(c);
    }
}

static void AppendVirtLine(str::Builder& out, Str cls, HWND hwnd, VirtCtrl* w) {
    Rect r = w->BoundsInWindow();
    if (r.dx <= 0 || r.dy <= 0) {
        return;
    }
    Kind k = w->GetKind();
    Str kindName = k ? Str(k) : StrL("none");
    Str name = w->name ? w->name : StrL("-");
    VirtText* text = AsVirtText(w);
    out.Append(fmt("virt class=%s hwnd=%lld kind=%s name=%s rect=%d,%d,%d,%d text=", cls, (i64)(uintptr_t)hwnd,
                   kindName, name, r.x, r.y, r.dx, r.dy));
    if (text) {
        AppendSanitized(out, text->s);
    }
    out.AppendChar('\n');
}

static void AppendVirtCtrl(str::Builder& out, Str cls, HWND hwnd, VirtCtrl* w, int depth) {
    if (!w || depth > 32 || !w->IsVisible()) {
        return;
    }
    AppendVirtLine(out, cls, hwnd, w);
    for (VirtCtrl* c : w->children) {
        AppendVirtCtrl(out, cls, hwnd, c, depth + 1);
    }
}

static bool VirtRootMatches(VirtRoot* root, Str classFilter, Str& clsOut) {
    if (!root || !root->hwnd || !IsWindow(root->hwnd) || !IsWindowVisible(root->hwnd)) {
        return false;
    }
    clsOut = VirtClassTemp(root->hwnd);
    if (len(clsOut) == 0) {
        return false;
    }
    return len(classFilter) == 0 || str::Eq(clsOut, classFilter);
}

void HideAllVirtTooltips() {
    for (VirtRoot* root : gLiveVirtRoots) {
        root->HideTooltip();
    }
}

void AppendVirtTreeDump(str::Builder& out, Str classFilter) {
    for (VirtRoot* root : gLiveVirtRoots) {
        Str cls;
        if (!VirtRootMatches(root, classFilter, cls)) {
            continue;
        }
        for (VirtCtrl* w : root->tops) {
            AppendVirtCtrl(out, cls, root->hwnd, w, 0);
        }
    }
}

ILayout* ElementFromPoint(VirtRoot* root, Point ptWindow, Point* ptLocalOut, u32 flags) {
    if (!root || len(root->tops) == 0 || !root->bounds.Contains(ptWindow)) {
        return nullptr;
    }
    if (root->layoutInPaint) {
        root->LayoutIfNeeded();
    }
    // reverse of the paint order: whatever is drawn last is on top
    for (int i = len(root->tops) - 1; i >= 0; i--) {
        ILayout* w = ElementFromPoint(root->tops[i], ptWindow, ptLocalOut, flags);
        if (w) {
            return w;
        }
    }
    return nullptr;
}

void VirtRoot::HideTooltip() {
    tooltipWnd = nullptr;
    if (tooltip) {
        tooltip->Delete();
    }
}

static VirtCtrl* VirtAtPoint(VirtRoot* root, Point ptWindow, Point* ptLocalOut, u32 flags = 0) {
    ILayout* el = ElementFromPoint(root, ptWindow, ptLocalOut, flags);
    return el ? el->AsVirtCtrl() : nullptr;
}

void VirtRoot::UpdateTooltip(Point ptWindow) {
    Point ptLocal{};
    VirtCtrl* w = VirtAtPoint(this, ptWindow, &ptLocal, vhfIncludeDisabled);
    TempStr tip{};
    Rect tipRc{};
    while (w) {
        Rect b = w->BoundsInWindow();
        tip = w->GetTooltipTemp({ptWindow.x - b.x, ptWindow.y - b.y});
        if (tip) {
            tipRc = b;
            break;
        }
        w = w->parent;
    }
    if (len(tip) == 0) {
        HideTooltip();
        return;
    }
    // already showing for this control: leave the bubble where it first appeared
    if (w == tooltipWnd && tooltip && tooltip->Count() > 0) {
        tooltip->SetSingle(tip, tipRc, false);
        return;
    }
    if (!tooltip && hwnd) {
        Tooltip::CreateArgs args;
        args.parent = hwnd;
        tooltip = new Tooltip();
        tooltip->Create(args);
    }
    if (tooltip) {
        tooltip->SetSingle(tip, tipRc, false);
        tooltipWnd = w;
    }
}

void VirtRoot::Invalidate(Rect rWindow) {
    if (!hwnd || rWindow.IsEmpty()) {
        return;
    }
    HwndInvalidateRect(hwnd, rWindow, false);
}

void VirtRoot::SetFocus(VirtCtrl* w) {
    if (w && !(w->IsHitTestable() && w->HasFlag(vwfFocusable))) {
        w = nullptr;
    }
    if (w == focused) {
        return;
    }
    VirtCtrl* prev = focused;
    focused = w;
    if (prev) {
        prev->SetFlag(vwfFocused, false);
        prev->Invalidate();
    }
    if (focused) {
        focused->SetFlag(vwfFocused, true);
        focused->Invalidate();
    }
}

static void CollectFocusable(VirtCtrl* w, Vec<VirtCtrl*>& out) {
    if (!w || !w->IsHitTestable()) {
        return;
    }
    if (w->HasFlag(vwfFocusable) && !w->HasFlag(vwfSkipTabStop)) {
        VecAppend(out, w);
    }
    for (VirtCtrl* c : w->children) {
        CollectFocusable(c, out);
    }
}

// a win32 control is in the ring if it says so (WS_TABSTOP) and can take focus
static bool IsCtrlTabStop(ControlBase* c) {
    HWND hwnd = c->hwnd;
    if (!hwnd || !::IsWindowVisible(hwnd) || !::IsWindowEnabled(hwnd)) {
        return false;
    }
    DWORD style = (DWORD)GetWindowLong(hwnd, GWL_STYLE);
    return (style & WS_TABSTOP) != 0;
}

void CollectTabStops(ILayout* root, Vec<TabStop>& out) {
    if (!root || IsCollapsed(root)) {
        return;
    }
    ControlBase* c = root->AsControl();
    if (c) {
        if (IsCtrlTabStop(c)) {
            VecAppend(out, TabStop{c, nullptr});
        }
        return;
    }
    VirtCtrl* w = root->AsVirtCtrl();
    if (w) {
        // a virtual control can hold more than one stop: its children are part
        // of the same tree
        Vec<VirtCtrl*> focusable;
        CollectFocusable(w, focusable);
        for (VirtCtrl* f : focusable) {
            VecAppend(out, TabStop{nullptr, f});
        }
        return;
    }
    int n = root->LayoutChildCount();
    for (int i = 0; i < n; i++) {
        CollectTabStops(root->LayoutChildAt(i), out);
    }
}

bool VirtRoot::TabNavigate(bool backwards) {
    Vec<VirtCtrl*> all;
    for (VirtCtrl* w : tops) {
        CollectFocusable(w, all);
    }
    int n = len(all);
    if (n == 0) {
        return false;
    }
    int idx = focused ? VecFind(all, focused) : -1;
    if (idx < 0) {
        idx = backwards ? n - 1 : 0;
    } else {
        idx = backwards ? idx - 1 : idx + 1;
        if (idx < 0) {
            idx = n - 1;
        } else if (idx >= n) {
            idx = 0;
        }
    }
    focusByMouse = false;
    SetFocus(all[idx]);
    HwndSetFocusForce(hwnd);
    return true;
}

void VirtRoot::SetCapture(VirtCtrl* w) {
    captured = w;
    if (w && hwnd) {
        ::SetCapture(hwnd);
    }
}

void VirtRoot::ReleaseCapture() {
    VirtCtrl* w = captured;
    captured = nullptr;
    if (!w) {
        return;
    }
    if (hwnd && ::GetCapture() == hwnd) {
        ::ReleaseCapture();
    }
    w->SetFlag(vwfPressed, false);
    w->OnCaptureLost();
    w->Invalidate();
}

void VirtRoot::ClearPressed() {
    VirtCtrl* w = pressed;
    if (!w) {
        return;
    }
    pressed = nullptr;
    w->SetFlag(vwfPressed, false);
    w->Invalidate();
}

void VirtRoot::ClearHover() {
    VirtCtrl* w = hovered;
    if (!w) {
        return;
    }
    hovered = nullptr;
    w->SetFlag(vwfHovered, false);
    w->OnMouseLeave();
    w->Invalidate();
}

// a wnd is going away: don't leave dangling hover / capture / focus pointers
void VirtRoot::OnWndDestroyed(VirtCtrl* w) {
    if (hovered == w) {
        hovered = nullptr;
    }
    if (captured == w) {
        captured = nullptr;
        if (hwnd && ::GetCapture() == hwnd) {
            ::ReleaseCapture();
        }
    }
    if (focused == w) {
        focused = nullptr;
    }
    if (pressed == w) {
        pressed = nullptr;
    }
    if (tooltipWnd == w) {
        HideTooltip();
    }
    // it can be one of the tops (the tree is rebuilt by deleting nodes and
    // laying out again), and those we must not paint or hit-test any more
    int idx = VecFind(tops, w);
    if (idx >= 0) {
        VecRemoveAt(tops, idx);
    }
}

static void FillMouseEvent(VirtMouseEvent& ev, VirtCtrl* target, Point ptWindow, Point ptLocal, bool captured,
                           WPARAM wp = 0) {
    ev.target = target;
    ev.hit = target;
    ev.ptWindow = ptWindow;
    ev.pt = captured ? ptWindow : ptLocal;
    // MK_* on the mouse message so posted clicks (tests) match a real Ctrl/Shift
    ev.isCtrl = IsCtrlPressed() || (wp & MK_CONTROL) != 0;
    ev.isShift = IsShiftPressed() || (wp & MK_SHIFT) != 0;
    ev.isAlt = IsAltPressed();
    ev.isLeftDown = (wp & MK_LBUTTON) != 0;
}

// walks up from target until someone consumes the event
static bool BubbleMouse(VirtCtrl* target, VirtMouseEvent& ev, bool (VirtCtrl::*handler)(VirtMouseEvent&)) {
    VirtCtrl* w = target;
    while (w) {
        Rect b = w->BoundsInWindow();
        ev.target = w;
        ev.pt = {ev.ptWindow.x - b.x, ev.ptWindow.y - b.y};
        if ((w->*handler)(ev)) {
            return true;
        }
        w = w->parent;
    }
    return false;
}

void VirtRoot::TrackMouseLeaveIfNeeded() {
    if (trackingMouseLeave || !hwnd) {
        return;
    }
    // posted moves (tests) are not the real cursor; TME_LEAVE would fire
    // at once and clear hover the move just set
    if (!HwndWindowRect(hwnd).Contains(GetCursorPosition())) {
        return;
    }
    TRACKMOUSEEVENT tme{sizeof(TRACKMOUSEEVENT)};
    tme.dwFlags = TME_LEAVE;
    tme.hwndTrack = hwnd;
    if (TrackMouseEvent(&tme)) {
        trackingMouseLeave = true;
    }
}

// WS_EX_NOACTIVATE cannot take focus. SetFocus on it drops the foreground
// window: the home-page About popup then closes on the Copy button's mouse-down.
static bool HwndTakesFocus(HWND hwnd) {
    if (!hwnd) {
        return false;
    }
    DWORD ex = (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    return (ex & WS_EX_NOACTIVATE) == 0;
}

// press a virtual control (mouse down, or a DBLCLK that is really a second click)
static bool BeginVirtPress(VirtRoot* root, VirtCtrl* target, Point ptWindow, Point ptLocal, int button, WPARAM wp = 0) {
    if (button != 0 && target->HasFlag(vwfPrimaryClickOnly)) {
        return false;
    }
    root->ClearPressed();
    HWND hwnd = root->hwnd;
    if (target->HasFlag(vwfFocusable)) {
        // virtual controls have no HWND. Keys go to whoever has Win32
        // focus, so a child Edit (Contents, filter) would keep them
        // after this click unless we take them back (issue #6033).
        if (hwnd && HwndTakesFocus(hwnd) && ::GetFocus() != hwnd) {
            ::SetFocus(hwnd);
        }
        root->SetFocus(target);
        root->focusByMouse = true;
    }
    root->pressed = target;
    target->SetFlag(vwfPressed, true);
    target->Invalidate();
    if (target->HasFlag(vwfCapturesMouse)) {
        root->SetCapture(target);
    }
    VirtMouseEvent ev;
    FillMouseEvent(ev, target, ptWindow, ptLocal, false, wp);
    ev.button = button;
    return BubbleMouse(target, ev, &VirtCtrl::OnMouseDown);
}

// a control under ptWindow, or one of its ancestors, scrolls with a touch pan
static bool CanPanAt(VirtRoot* root, Point ptWindow) {
    Point ptLocal;
    for (VirtCtrl* w = VirtAtPoint(root, ptWindow, &ptLocal); w; w = w->parent) {
        if (w->onPan.IsValid()) {
            return true;
        }
    }
    return false;
}

static Point GesturePtInWindow(HWND hwnd, POINTS pts) {
    Point pt = HwndScreenToClient(hwnd, Point(pts.x, pts.y));
    UnmirrorRtl(hwnd, pt);
    return pt;
}

// Windows pans with one finger only in windows with scrollbars; our lists draw
// their own, so without this a touch drag on them becomes a mouse drag
static bool OnGestureNotify(VirtRoot* root, GESTURENOTIFYSTRUCT* gn, LRESULT& res) {
    if (!CanPanAt(root, GesturePtInWindow(root->hwnd, gn->ptsLocation))) {
        return false;
    }
    GESTURECONFIG gc{};
    gc.dwID = GID_PAN;
    gc.dwWant = GC_PAN | GC_PAN_WITH_SINGLE_FINGER_VERTICALLY | GC_PAN_WITH_GUTTER | GC_PAN_WITH_INERTIA;
    gc.dwBlock = GC_PAN_WITH_SINGLE_FINGER_HORIZONTALLY;
    SetGestureConfig(root->hwnd, 0, 1, &gc, sizeof(gc));
    res = 0;
    return true;
}

// a touch pan scrolls what is under where it started, the way the wheel does
// (issue #6359)
static bool OnGesture(VirtRoot* root, HGESTUREINFO hgi, LRESULT& res) {
    GESTUREINFO gi{};
    gi.cbSize = sizeof(gi);
    if (!GetGestureInfo(hgi, &gi) || gi.dwID != GID_PAN) {
        return false;
    }
    Point pt = GesturePtInWindow(root->hwnd, gi.ptsLocation);
    if (gi.dwFlags & GF_BEGIN) {
        root->panStart = pt;
        root->panLastY = pt.y;
        root->panActive = CanPanAt(root, pt);
    }
    if (!root->panActive) {
        return false;
    }
    int dy = pt.y - root->panLastY;
    root->panLastY = pt.y;
    if (gi.dwFlags & GF_END) {
        root->panActive = false;
    }
    Point ptLocal;
    VirtCtrl* target = dy != 0 ? VirtAtPoint(root, root->panStart, &ptLocal) : nullptr;
    if (target) {
        VirtMouseEvent ev;
        FillMouseEvent(ev, target, root->panStart, ptLocal, false, 0);
        ev.panDy = dy;
        BubbleMouse(target, ev, &VirtCtrl::OnPan);
    }
    CloseGestureInfoHandle(hgi);
    res = 0;
    return true;
}

bool VirtRoot::OnMessage(UINT msg, WPARAM wp, LPARAM lp, LRESULT& res) {
    if (len(tops) == 0) {
        return false;
    }
    res = 0;
    Point ptWindow{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    Point ptLocal{0, 0};

    switch (msg) {
        case WM_MOUSEMOVE: {
            TrackMouseLeaveIfNeeded();
            VirtCtrl* target = captured;
            if (target) {
                ptLocal = ptWindow;
            } else {
                target = VirtAtPoint(this, ptWindow, &ptLocal);
            }
            if (target != hovered) {
                ClearHover();
                if (target) {
                    hovered = target;
                    target->SetFlag(vwfHovered, true);
                    target->OnMouseEnter();
                    target->Invalidate();
                }
            }
            if (!target) {
                return false;
            }
            VirtMouseEvent ev;
            FillMouseEvent(ev, target, ptWindow, ptLocal, captured != nullptr, wp);
            if (captured) {
                return target->OnMouseMove(ev);
            }
            return BubbleMouse(target, ev, &VirtCtrl::OnMouseMove);
        }

        case WM_MOUSELEAVE:
            trackingMouseLeave = false;
            ClearHover();
            HideTooltip();
            return false;

        case WM_CAPTURECHANGED: {
            // someone else took the mouse (or the window lost it): whoever was
            // tracking it has to stop, otherwise it keeps reacting to plain
            // mouse moves. Our own ReleaseCapture() clears `captured` first,
            // so this only fires for captures lost from the outside
            if (captured) {
                VirtCtrl* w = captured;
                captured = nullptr;
                w->SetFlag(vwfPressed, false);
                w->OnCaptureLost();
                w->Invalidate();
            }
            return false; // the window may still want it
        }

        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN: {
            VirtCtrl* target = VirtAtPoint(this, ptWindow, &ptLocal);
            if (!target) {
                ClearPressed();
                SetFocus(nullptr);
                return false;
            }
            int button = (msg == WM_LBUTTONDOWN) ? 0 : ((msg == WM_RBUTTONDOWN) ? 1 : 2);
            return BeginVirtPress(this, target, ptWindow, ptLocal, button, wp);
        }

        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
        case WM_MBUTTONUP: {
            VirtCtrl* activePress = captured ? captured : pressed;
            if (msg != WM_LBUTTONUP && activePress && activePress->HasFlag(vwfPrimaryClickOnly)) {
                return false;
            }
            bool wasCaptured = captured != nullptr;
            VirtCtrl* target = captured;
            if (target) {
                ptLocal = ptWindow;
            } else {
                target = VirtAtPoint(this, ptWindow, &ptLocal);
            }
            if (!target) {
                ClearPressed();
                return false;
            }
            VirtMouseEvent ev;
            FillMouseEvent(ev, target, ptWindow, ptLocal, wasCaptured, wp);
            ev.button = (msg == WM_LBUTTONUP) ? 0 : ((msg == WM_RBUTTONUP) ? 1 : 2);
            // like the rest of the app, a click only counts when the button
            // went down and up on the same wnd
            bool wasPressed = wasCaptured || (pressed == target);
            ClearPressed();
            if (!wasPressed) {
                return false;
            }
            bool didHandle;
            if (wasCaptured) {
                didHandle = target->OnMouseUp(ev);
                ReleaseCapture();
            } else {
                didHandle = BubbleMouse(target, ev, &VirtCtrl::OnMouseUp);
            }
            return didHandle;
        }

        case WM_LBUTTONDBLCLK: {
            VirtCtrl* target = VirtAtPoint(this, ptWindow, &ptLocal);
            if (!target) {
                return false;
            }
            VirtMouseEvent ev;
            FillMouseEvent(ev, target, ptWindow, ptLocal, false, wp);
            if (BubbleMouse(target, ev, &VirtCtrl::OnDoubleClick)) {
                return true;
            }
            // CS_DBLCLKS turns a fast second press into DBLCLK instead of DOWN.
            // onClick-only buttons (Find Next/Prev, issue #6035) would otherwise
            // ignore it until the double-click timeout. Treat it as another press
            // so the following UP fires onClick.
            return BeginVirtPress(this, target, ptWindow, ptLocal, 0, wp);
        }

        case WM_MOUSEWHEEL: {
            // wheel messages carry screen coords
            ptWindow = HwndScreenToClient(hwnd, Point(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)));
            UnmirrorRtl(hwnd, ptWindow);
            VirtCtrl* target = VirtAtPoint(this, ptWindow, &ptLocal);
            if (!target) {
                return false;
            }
            VirtMouseEvent ev;
            FillMouseEvent(ev, target, ptWindow, ptLocal, false, wp);
            ev.wheelDelta = GET_WHEEL_DELTA_WPARAM(wp);
            return BubbleMouse(target, ev, &VirtCtrl::OnMouseWheel);
        }

        case WM_GESTURENOTIFY:
            return OnGestureNotify(this, (GESTURENOTIFYSTRUCT*)lp, res);

        case WM_GESTURE:
            return OnGesture(this, (HGESTUREINFO)lp, res);

        case WM_CONTEXTMENU: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (pt.x == -1 && pt.y == -1) {
                return false;
            }
            ptWindow = HwndScreenToClient(hwnd, Point(pt.x, pt.y));
            UnmirrorRtl(hwnd, ptWindow);
            VirtCtrl* target = VirtAtPoint(this, ptWindow, &ptLocal);
            if (!target) {
                return false;
            }
            VirtMouseEvent ev;
            FillMouseEvent(ev, target, ptWindow, ptLocal, false, wp);
            return BubbleMouse(target, ev, &VirtCtrl::OnContextMenu);
        }

        case WM_SETCURSOR: {
            Point pt = HwndGetCursorPos(hwnd);
            UnmirrorRtl(hwnd, pt);
            VirtCtrl* target = VirtAtPoint(this, pt, &ptLocal);
            while (target) {
                Rect b = target->BoundsInWindow();
                if (target->OnSetCursor({pt.x - b.x, pt.y - b.y})) {
                    res = TRUE;
                    return true;
                }
                target = target->parent;
            }
            return false;
        }

        case WM_KEYDOWN: {
            int vk = (int)wp;
            bool isCtrl = IsCtrlPressed();
            bool isAlt = IsAltPressed();
            if (vk == VK_TAB && !isCtrl && !isAlt) {
                if (TabNavigate(IsShiftPressed())) {
                    return true;
                }
                return false;
            }
            if (!focused) {
                return false;
            }
            if (focusByMouse && (vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT || vk == VK_HOME ||
                                 vk == VK_END || vk == VK_PRIOR || vk == VK_NEXT)) {
                focusByMouse = false;
                focused->Invalidate();
            }
            VirtKeyEvent ev;
            ev.vkey = vk;
            ev.isCtrl = isCtrl;
            ev.isShift = IsShiftPressed();
            ev.isAlt = isAlt;
            VirtCtrl* w = focused;
            while (w) {
                ev.target = w;
                if (w->OnKeyDown(ev)) {
                    return true;
                }
                w = w->parent;
            }
            return false;
        }

        case WM_CHAR: {
            if (!focused) {
                return false;
            }
            return focused->OnChar((int)wp);
        }
    }
    return false;
}

// scrolls `self` three lines per wheel notch
template <typename T>
static void WheelScroll(T* self, VirtMouseEvent* ev) {
    if (ev->wheelDelta == 0) {
        return;
    }
    int lines = -(ev->wheelDelta * 3) / WHEEL_DELTA;
    if (self->ScrollBy(lines * self->lineDy)) {
        ev->didHandle = true;
    }
}

// the content follows the finger
template <typename T>
static void PanByFinger(T* ctrl, VirtMouseEvent* ev) {
    if (ctrl->ScrollBy(-ev->panDy)) {
        ev->didHandle = true;
    }
}

//--- ScrollBox

static Kind kindScrollBox = "scrollBox";

ScrollBox::ScrollBox(ILayout* childIn) {
    kind = kindScrollBox;
    child = childIn;
    flags |= vwfClipChildren;
    onMouseWheel = MkMethod1<ScrollBox, VirtMouseEvent*, &ScrollBox::OnMouseWheel>(this);
}

ScrollBox::~ScrollBox() {
    delete child;
    child = nullptr;
}

Size ScrollBox::Layout(Constraints bc) {
    Constraints cc = bc;
    cc.min = {0, 0};
    cc.max.dy = Inf;
    if (child) {
        contentSize = child->Layout(cc);
    } else {
        contentSize = {};
    }
    Size sz = contentSize;
    if (bc.HasBoundedHeight()) {
        sz.dy = std::min(sz.dy, bc.max.dy);
    }
    return bc.Constrain(sz);
}

void ScrollBox::SetBounds(Rect r) {
    VirtCtrl::SetBounds(r);
    scrollY = ClampI(scrollY, 0, MaxScrollY());
    if (child) {
        child->SetBounds({r.x, r.y - scrollY, r.dx, contentSize.dy});
    }
    UpdateScrollbar();
}

void ScrollBox::SetRoot(VirtRoot* r) {
    VirtCtrl::SetRoot(r);
    if (!child) {
        return;
    }
    Vec<VirtCtrl*> inner;
    CollectVirtCtrls(child, inner);
    for (VirtCtrl* w : inner) {
        w->SetRoot(r);
    }
}

void ScrollBox::Paint(VirtPaintCtx& ctx) {
    if (!child) {
        return;
    }
    Rect clip = ctx.clip.Intersect(ctx.bounds);
    if (clip.IsEmpty()) {
        return;
    }
    ctx.gfx->PushClip(clip);
    Vec<VirtCtrl*> inner;
    CollectVirtCtrls(child, inner);
    for (VirtCtrl* w : inner) {
        w->PaintTree(ctx.gfx, {0, 0}, clip);
    }
    ctx.gfx->PopClip();
}

int ScrollBox::MinIntrinsicHeight(int width) {
    return child ? child->MinIntrinsicHeight(width) : 0;
}

int ScrollBox::MinIntrinsicWidth(int height) {
    return child ? child->MinIntrinsicWidth(height) : 0;
}

Size ScrollBox::GetIdealSize() {
    return contentSize;
}

int ScrollBox::LayoutChildCount() {
    return child ? 1 : 0;
}

ILayout* ScrollBox::LayoutChildAt(int) {
    return child;
}

int ScrollBox::MaxScrollY() const {
    int visible = bounds.dy;
    int res = contentSize.dy - visible;
    return res > 0 ? res : 0;
}

bool ScrollBox::ScrollTo(int y) {
    int maxY = MaxScrollY();
    y = ClampI(y, 0, maxY);
    if (y == scrollY) {
        UpdateScrollbar();
        return false;
    }
    scrollY = y;
    if (child) {
        Rect r = lastBounds;
        child->SetBounds({r.x, r.y - scrollY, r.dx, contentSize.dy});
    }
    UpdateScrollbar();
    Invalidate();
    return true;
}

bool ScrollBox::ScrollBy(int dy) {
    return ScrollTo(scrollY + dy);
}

bool ScrollBox::ScrollPage(int dir) {
    return ScrollBy(dir * bounds.dy);
}

void ScrollBox::OnMouseWheel(VirtMouseEvent* ev) {
    WheelScroll(this, ev);
}

void ScrollBox::OnVScroll(WPARAM wp) {
    int visible = bounds.dy;
    switch (LOWORD(wp)) {
        case SB_TOP:
            ScrollTo(0);
            break;
        case SB_BOTTOM:
            ScrollTo(MaxScrollY());
            break;
        case SB_LINEUP:
            ScrollBy(-lineDy);
            break;
        case SB_LINEDOWN:
            ScrollBy(lineDy);
            break;
        case SB_PAGEUP:
            ScrollBy(-visible);
            break;
        case SB_PAGEDOWN:
            ScrollBy(visible);
            break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: {
            HWND hwnd = GetHwnd();
            if (hwnd) {
                SCROLLINFO si{};
                si.cbSize = sizeof(si);
                si.fMask = SIF_TRACKPOS;
                if (GetScrollInfo(hwnd, SB_VERT, &si)) {
                    ScrollTo(si.nTrackPos);
                    break;
                }
            }
            ScrollTo(HIWORD(wp));
            break;
        }
    }
}

void ScrollBox::UpdateScrollbar() {
    HWND hwnd = GetHwnd();
    if (!syncScrollbar || !hwnd) {
        return;
    }
    SCROLLINFO si{};
    si.cbSize = sizeof(si);
    si.fMask = SIF_ALL;
    si.nMin = 0;
    si.nMax = contentSize.dy > 0 ? contentSize.dy - 1 : 0;
    si.nPage = (UINT)std::max(bounds.dy, 0);
    si.nPos = scrollY;
    SetScrollInfo(hwnd, SB_VERT, &si, TRUE);
}

//--- VirtListBox

static Kind kindVirtCtrlListBox = "virtCtrlListBox";

VirtListBox::VirtListBox() {
    onMouseDown = MkMethod1<VirtListBox, VirtMouseEvent*, &VirtListBox::OnMouseDown>(this);
    onMouseUp = MkMethod1<VirtListBox, VirtMouseEvent*, &VirtListBox::OnMouseUp>(this);
    onMouseMove = MkMethod1<VirtListBox, VirtMouseEvent*, &VirtListBox::OnMouseMove>(this);
    onMouseLeave = MkMethod0<VirtListBox, &VirtListBox::OnMouseLeave>(this);
    onMouseWheel = MkMethod1<VirtListBox, VirtMouseEvent*, &VirtListBox::OnMouseWheel>(this);
    onPan = MkMethod1<VirtListBox, VirtMouseEvent*, &VirtListBox::OnPan>(this);
    // Wire the mouse hook separately from the list's item-activation callback.
    VirtCtrl::onDoubleClick = MkMethod1<VirtListBox, VirtMouseEvent*, &VirtListBox::OnDoubleClick>(this);
    onKeyDown = MkMethod1<VirtListBox, VirtKeyEvent*, &VirtListBox::OnKeyDown>(this);
    onCaptureLost = MkMethod0<VirtListBox, &VirtListBox::OnCaptureLost>(this);

    kind = kindVirtCtrlListBox;
    colorDefaults = gColsListBox;
    nColors = kColListCount;
    // like a win32 listbox: takes the focus and is in the window's tab ring, so
    // the arrow keys reach OnKeyDown()
    flags |= vwfClipChildren | vwfFocusable;
}

VirtListBox::~VirtListBox() {
    delete model;
}

// scaling has to work before the tree is attached to a window, which is when
// the owner asks for the row height to decide how tall to make the window
int VirtListBox::GetDpi() {
    HWND h = GetHwnd();
    return h ? RoundUp(DpiGetForHwnd(h), 4) : dpi;
}

int VirtListBox::ItemsCount() {
    return model ? model->ItemsCount() : 0;
}

int VirtListBox::GetItemHeight() {
    if (itemDy > 0) {
        return itemDy;
    }
    Size sz = PlatformFontMeasureText(font, StrL("Ag"));
    int dy = sz.dy + DpiScaleByDpi(GetDpi(), 4);
    if (dy < 1) {
        dy = 1;
    }
    return dy;
}

int VirtListBox::ViewportDy() {
    int dy = bounds.dy - padding.top - padding.bottom;
    return dy > 0 ? dy : 0;
}

bool VirtListBox::HasVarRows() {
    return len(rowYs) == ItemsCount() + 1;
}

int VirtListBox::ContentDy() {
    if (HasVarRows()) {
        return rowYs[ItemsCount()];
    }
    return ItemsCount() * GetItemHeight();
}

int VirtListBox::RowTop(int idx) {
    return HasVarRows() ? rowYs[idx] : idx * GetItemHeight();
}

int VirtListBox::RowDy(int idx) {
    return HasVarRows() ? rowYs[idx + 1] - rowYs[idx] : GetItemHeight();
}

// the row at content offset y; clamped to the last row's index + 1
int VirtListBox::RowFromY(int y) {
    if (!HasVarRows()) {
        int dy = GetItemHeight();
        return (dy > 0) ? y / dy : 0;
    }
    // the last row whose top is at or above y
    int lo = 0;
    int hi = ItemsCount();
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (rowYs[mid + 1] <= y) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

// Rows wrap their text to the width they get, so heights are asked for again
// whenever that width changes; the width always leaves the scrollbar strip
// out, so appearing / disappearing of the scrollbar can't re-wrap the rows.
void VirtListBox::RemeasureItems() {
    VecReset(rowYs);
    if (!onMeasureItems.IsValid()) {
        return;
    }
    int dx = ContentRectLocal().dx - DpiScaleByDpi(GetDpi(), 10);
    measuredDx = dx;
    int n = ItemsCount();
    if (n <= 0 || dx <= 0) {
        return;
    }
    Vec<int> heights;
    MeasureItemsEvent ev;
    ev.listBox = this;
    ev.itemsDx = dx;
    ev.heights = &heights;
    onMeasureItems.Call(&ev);
    if (len(heights) != n) {
        return;
    }
    int y = 0;
    VecAppend(rowYs, 0);
    for (int i = 0; i < n; i++) {
        y += std::max(heights[i], 1);
        VecAppend(rowYs, y);
    }
    scrollY = ClampI(scrollY, 0, MaxScrollY());
}

// the viewport rounded down to whole rows: a row cut in half by the bottom of
// the list reads as a rendering glitch, so the strip below the last whole row
// is left empty and never scrolled into. Rows of varying heights are taller
// than that glitch-sized sliver, so they scroll freely instead.
int VirtListBox::UsableDy() {
    if (!wholeRows || HasVarRows()) {
        return ViewportDy();
    }
    int dy = GetItemHeight();
    int usable = (ViewportDy() / dy) * dy;
    return usable > 0 ? usable : ViewportDy();
}

int VirtListBox::MaxScrollY() {
    int res = ContentDy() - UsableDy();
    return res > 0 ? res : 0;
}

int VirtListBox::ScrollbarDx() {
    if (MaxScrollY() <= 0) {
        return 0;
    }
    return DpiScaleByDpi(GetDpi(), 10);
}

Rect VirtListBox::ContentRectLocal() {
    Rect r{0, 0, bounds.dx, bounds.dy};
    r.SubTB(padding.top, padding.bottom);
    r.SubLR(padding.left, padding.right);
    return r;
}

// the content minus the strip the scrollbar sits in
Rect VirtListBox::ItemsRectLocal() {
    Rect r = ContentRectLocal();
    r.dx -= ScrollbarDx();
    return r;
}

Rect VirtListBox::ScrollbarRectLocal() {
    int dx = ScrollbarDx();
    if (dx == 0) {
        return {};
    }
    Rect r = ContentRectLocal();
    return {r.Right() - dx, r.y, dx, r.dy};
}

// null when there is nothing to scroll
Rect VirtListBox::ThumbRectLocal() {
    Rect sb = ScrollbarRectLocal();
    if (sb.IsEmpty()) {
        return {};
    }
    int contentDy = ContentDy();
    int visibleDy = UsableDy();
    int minDy = DpiScaleByDpi(GetDpi(), gGuiRoundedPopups ? 30 : 20);
    int thumbDy = Scale(sb.dy, visibleDy, contentDy);
    thumbDy = ClampI(thumbDy, std::min(minDy, sb.dy), sb.dy);
    int maxY = MaxScrollY();
    int y = (maxY > 0) ? Scale(sb.dy - thumbDy, scrollY, maxY) : 0;
    return {sb.x, sb.y + y, sb.dx, thumbDy};
}

Size VirtListBox::GetIdealSize() {
    int nLines = idealSizeLines;
    if (nLines <= 0) {
        nLines = std::min(ItemsCount(), 16);
        nLines = std::max(nLines, 1);
    }
    int dx = (idealSizeDx > 0) ? idealSizeDx : DpiScaleByDpi(GetDpi(), 120);
    int dy = (GetItemHeight() * nLines) + padding.top + padding.bottom;
    return {dx, dy};
}

void VirtListBox::SetBounds(Rect r) {
    VirtCtrl::SetBounds(r);
    if (onMeasureItems.IsValid() && (ContentRectLocal().dx - DpiScaleByDpi(GetDpi(), 10)) != measuredDx) {
        RemeasureItems();
    }
    // a taller viewport can make the current scroll position invalid
    scrollY = ClampI(scrollY, 0, MaxScrollY());
    if (pendingVisibleIdx >= 0) {
        int idx = pendingVisibleIdx;
        pendingVisibleIdx = -1;
        EnsureVisible(idx);
    }
}

bool VirtListBox::ScrollTo(int y) {
    y = ClampI(y, 0, MaxScrollY());
    if (y == scrollY) {
        return false;
    }
    scrollY = y;
    Invalidate();
    onScrolled.Call();
    return true;
}

bool VirtListBox::ScrollBy(int dy) {
    return ScrollTo(scrollY + dy);
}

void VirtListBox::EnsureVisible(int idx) {
    int n = ItemsCount();
    if (idx < 0 || idx >= n) {
        return;
    }
    int visibleDy = UsableDy();
    if (visibleDy <= 0) {
        // not laid out yet (a caller can select before the first layout);
        // scrolling now would be against a zero-height viewport
        pendingVisibleIdx = idx;
        return;
    }
    int top = RowTop(idx);
    int dy = RowDy(idx);
    if (top < scrollY) {
        ScrollTo(top);
        return;
    }
    if (top + dy > scrollY + visibleDy) {
        // a row taller than the viewport scrolls to its top
        ScrollTo(dy > visibleDy ? top : top + dy - visibleDy);
    }
}

int VirtListBox::GetCurrentSelection() {
    return selIdx;
}

void VirtListBox::EnsureSelectedSize() {
    int n = ItemsCount();
    if (len(selected) == n) {
        return;
    }
    VecReset(selected);
    if (n <= 0) {
        return;
    }
    u8* p = VecAppendBlanks(selected, n);
    if (p) {
        memset(p, 0, (size_t)n);
    }
    if (selIdx >= 0 && selIdx < n) {
        selected[selIdx] = 1;
    }
}

bool VirtListBox::IsSelected(int idx) {
    if (idx < 0 || idx >= ItemsCount()) {
        return false;
    }
    if (!multiSelect) {
        return idx == selIdx;
    }
    EnsureSelectedSize();
    return selected[idx] != 0;
}

int VirtListBox::SelectedCount() {
    if (!multiSelect) {
        return selIdx >= 0 ? 1 : 0;
    }
    EnsureSelectedSize();
    int n = 0;
    for (u8 v : selected) {
        if (v) {
            n++;
        }
    }
    return n;
}

void VirtListBox::GetSelectedIndices(Vec<int>& out) {
    VecReset(out);
    if (!multiSelect) {
        if (selIdx >= 0) {
            VecAppend(out, selIdx);
        }
        return;
    }
    EnsureSelectedSize();
    int n = ItemsCount();
    for (int i = 0; i < n; i++) {
        if (selected[i]) {
            VecAppend(out, i);
        }
    }
}

void VirtListBox::ToggleSelected(int idx) {
    if (idx < 0 || idx >= ItemsCount()) {
        return;
    }
    EnsureSelectedSize();
    selected[idx] = selected[idx] ? 0 : 1;
}

// Exclusive of other items; caret at `to`, anchor at `from`.
void VirtListBox::SelectRange(int from, int to) {
    int n = ItemsCount();
    if (n == 0) {
        return;
    }
    from = ClampI(from, 0, n - 1);
    to = ClampI(to, 0, n - 1);
    if (!multiSelect) {
        SetCurrentSelection(to);
        return;
    }
    EnsureSelectedSize();
    int a = std::min(from, to);
    int b = std::max(from, to);
    for (int i = 0; i < n; i++) {
        selected[i] = (i >= a && i <= b) ? 1 : 0;
    }
    anchorIdx = from;
    selIdx = to;
    EnsureVisible(to);
    Invalidate();
}

void VirtListBox::SelectAll() {
    int n = ItemsCount();
    if (n == 0 || !multiSelect) {
        return;
    }
    EnsureSelectedSize();
    for (int i = 0; i < n; i++) {
        selected[i] = 1;
    }
    if (selIdx < 0) {
        selIdx = 0;
    }
    if (anchorIdx < 0) {
        anchorIdx = selIdx;
    }
    Invalidate();
    onSelectionChanged.Call();
}

bool VirtListBox::SetCurrentSelection(int idx) {
    if (idx < 0) {
        idx = -1;
    } else if (idx >= ItemsCount()) {
        return false;
    }
    selIdx = idx;
    anchorIdx = idx;
    if (multiSelect) {
        int n = ItemsCount();
        VecReset(selected);
        if (n > 0) {
            u8* p = VecAppendBlanks(selected, n);
            if (p) {
                memset(p, 0, (size_t)n);
            }
        }
        if (idx >= 0) {
            selected[idx] = 1;
        }
    }
    Invalidate();
    EnsureVisible(idx);
    return true;
}

bool VirtListBox::SelectAndNotify(int idx) {
    if (!multiSelect && idx == selIdx) {
        return false;
    }
    if (!SetCurrentSelection(idx)) {
        return false;
    }
    onSelectionChanged.Call();
    return true;
}

void VirtListBox::ApplyClick(int idx, bool ctrl, bool shift) {
    if (!multiSelect) {
        SelectAndNotify(idx);
        return;
    }
    if (shift) {
        if (anchorIdx < 0) {
            anchorIdx = (selIdx >= 0) ? selIdx : idx;
        }
        SelectRange(anchorIdx, idx);
    } else if (ctrl) {
        ToggleSelected(idx);
        selIdx = idx;
        EnsureVisible(idx);
        Invalidate();
    } else {
        SetCurrentSelection(idx);
    }
    onSelectionChanged.Call();
}

void VirtListBox::ApplyNav(int idx, bool ctrl, bool shift) {
    if (!multiSelect) {
        SelectAndNotify(idx);
        return;
    }
    if (shift) {
        if (anchorIdx < 0) {
            anchorIdx = (selIdx >= 0) ? selIdx : idx;
        }
        SelectRange(anchorIdx, idx);
    } else if (ctrl) {
        selIdx = idx;
        EnsureVisible(idx);
        Invalidate();
    } else {
        SetCurrentSelection(idx);
    }
    onSelectionChanged.Call();
}

void VirtListBox::SetModel(ListBoxModel* m) {
    if (model && (model != m)) {
        delete model;
    }
    model = m;
    selIdx = -1;
    anchorIdx = -1;
    VecReset(selected);
    // the items are new even when the model object is the same one refilled
    scrollY = 0;
    RemeasureItems();
    Invalidate();
}

// ptLocal is relative to our bounds; -1 when it isn't on an item
int VirtListBox::ItemFromPoint(Point ptLocal) {
    Rect r = ItemsRectLocal();
    if (!r.Contains(ptLocal)) {
        return -1;
    }
    int idx = RowFromY(ptLocal.y - r.y + scrollY);
    if (idx < 0 || idx >= ItemsCount()) {
        return -1;
    }
    return idx;
}

// what an owner draws into, and where an in-place editor goes
Rect VirtListBox::ItemRect(int idx) {
    if (idx < 0 || idx >= ItemsCount()) {
        return {};
    }
    Rect content = ContentRectInWindow();
    content.dy = UsableDy();
    Rect r = {content.x, content.y + RowTop(idx) - scrollY, content.dx - ScrollbarDx(), RowDy(idx)};
    if ((!wholeRows || HasVarRows()) && r.Bottom() > content.y && r.y < content.Bottom()) {
        return r; // shown, maybe cut by an edge
    }
    if (r.y < content.y || r.Bottom() > content.Bottom()) {
        return {}; // not (fully) visible
    }
    return r;
}

static Rect Win11ListRowRect(Rect r, int dpi, int* radiusOut) {
    int insetX = DpiScaleByDpi(dpi, 4);
    int insetY = std::max(1, DpiScaleByDpi(dpi, 2));
    Rect sel = {r.x + insetX, r.y + insetY, r.dx - (2 * insetX), r.dy - (2 * insetY)};
    if (radiusOut) {
        *radiusOut = sel.dy > 0 ? std::min(DpiScaleByDpi(dpi, 4), sel.dy / 2) : 0;
    }
    return sel;
}

// selected row; in the windows 11 look, an inset rounded highlight with a left accent pill
void VirtListBox::PaintListSelection(Gfx* gfx, Rect r, Color colSel, bool rtl) {
    if (!gGuiRoundedPopups) {
        gfx->FillRect(r, colSel);
        return;
    }
    int radius = 0;
    Rect sel = Win11ListRowRect(r, GetDpi(), &radius);
    if (sel.dx <= 0 || sel.dy <= 0) {
        gfx->FillRect(r, colSel);
        return;
    }
    gfx->FillRoundedRect(sel, radius, colSel);
    PaintListAccentPill(gfx, sel, rtl, true);
}

// inset rounded hover/pressed fill for a row in the windows 11 look
void VirtListBox::PaintListHover(Gfx* gfx, Rect r, Color colFill) {
    if (!gGuiRoundedPopups || ColorSkipsPaint(colFill)) {
        return;
    }
    int radius = 0;
    Rect hr = Win11ListRowRect(r, GetDpi(), &radius);
    if (!hr.IsEmpty()) {
        gfx->FillRoundedRect(hr, radius, colFill);
    }
}

// accent pill at the start (end when rtl) of a selected row in the windows 11 look
void VirtListBox::PaintListAccentPill(Gfx* gfx, Rect sel, bool rtl, bool evenUnfocused) {
    Color accent = gColsEdit[kColEditFocusLine];
    if (!gGuiRoundedPopups || accent == kColorUnset || (!evenUnfocused && !HasFlag(vwfFocused))) {
        return;
    }
    int dpi = GetDpi();
    int pillDx = DpiScaleByDpi(dpi, 3);
    int pillDy = std::min(DpiScaleByDpi(dpi, 16), sel.dy - DpiScaleByDpi(dpi, 8));
    if (pillDy <= 0) {
        return;
    }
    int x = rtl ? sel.Right() - pillDx : sel.x;
    Rect pill = {x, sel.y + ((sel.dy - pillDy) / 2), pillDx, pillDy};
    gfx->FillRoundedRect(pill, pillDx / 2, accent);
}

void VirtListBox::Paint(VirtPaintCtx& ctx) {
    Color colBg = GetColor(kColListBg);
    ctx.gfx->FillRect(ctx.bounds, colBg);
    int n = ItemsCount();
    Rect clip = ctx.clip.Intersect(ctx.bounds);
    bool isFocused = HasFlag(vwfFocused);
    if (clip.IsEmpty()) {
        return;
    }
    if (n == 0 && len(emptyText) > 0 && font) {
        int dpi = GetDpi();
        Rect tr = ctx.content;
        tr.SubLR(DpiScaleByDpi(dpi, 12), DpiScaleByDpi(dpi, 12));
        tr.SubTB(DpiScaleByDpi(dpi, 16), 0);
        Color fg = GetColor(kColListText);
        u8 emptyAlpha = (gGuiRoundedPopups && !ColorSkipsPaint(colBg) && !IsLightColor(colBg)) ? 0xc5 : 0x9e;
        Color col = (fg == kColorUnset || ColorSkipsPaint(colBg)) ? fg : BlendOver(fg, colBg, emptyAlpha);
        if (!tr.IsEmpty()) {
            ctx.gfx->DrawText(emptyText, tr, gfxTextCenter | gfxTextWrap, font, col);
        }
    }

    if (n > 0) {
        if (!gGuiRoundedPopups) {
            hoverIdx = -1;
            pressedIdx = -1;
        }
        // ctx.content is our bounds minus padding, so the items area only differs
        // from it by the strip the scrollbar takes on the right
        Rect items = ctx.content;
        items.dx -= ScrollbarDx();
        // whole rows only unless !wholeRows: the strip below the last one stays background
        items.dy = UsableDy();
        if (items.dy <= 0 || items.dx <= 0) {
            return;
        }
        int first = std::min(RowFromY(scrollY), n - 1);
        int last = std::min(RowFromY(scrollY + items.dy - 1), n - 1);

        // the selection stands out more while the list has the keyboard focus,
        // like a win32 listbox's
        Color colSel = GetColor(isFocused ? kColListSelFocused : kColListSel);
        if (colSel == kColorUnset && !ColorSkipsPaint(colBg)) {
            colSel = AccentColor(colBg, isFocused ? 45 : 25);
        }

        // rows at the top and bottom of the viewport can be cut in half by it
        int dpi = GetDpi();
        int padX = DpiScaleByDpi(dpi, gGuiRoundedPopups ? 12 : 4);
        bool lightList = !ColorSkipsPaint(colBg) && IsLightColor(colBg);
        Color colHover = gGuiRoundedPopups
                             ? BlendOver(lightList ? kColBlack : kColWhite, colBg, lightList ? 0x09 : 0x0f)
                             : kColorUnset;
        Color colSelHover = gGuiRoundedPopups
                                ? BlendOver(lightList ? kColBlack : kColWhite, colBg, lightList ? 0x06 : 0x0a)
                                : kColorUnset;
        Color colPressed = gGuiRoundedPopups
                               ? BlendOver(lightList ? kColBlack : kColWhite, colBg, lightList ? 0x06 : 0x0a)
                               : kColorUnset;
        ctx.gfx->PushClip(clip);
        for (int i = first; i <= last; i++) {
            Rect r = {items.x, items.y + RowTop(i) - scrollY, items.dx, RowDy(i)};
            bool isSel = IsSelected(i);
            bool isHov = (i == hoverIdx);
            bool isPrs = (i == pressedIdx);
            if (onDrawItem.IsValid()) {
                DrawItemEvent ev;
                ev.listBox = this;
                ev.gfx = ctx.gfx;
                ev.itemRect = r;
                ev.itemIndex = i;
                ev.selected = isSel;
                ev.hovered = isHov;
                ev.pressed = isPrs;
                onDrawItem.Call(&ev);
            } else {
                bool rtl = HwndIsRtl(GetHwnd());
                if (isSel) {
                    Color fill = colSel;
                    if (gGuiRoundedPopups) {
                        // WinUI 3: SelectedPointerOver = Tertiary, SelectedPressed = Secondary
                        fill = isPrs ? colHover : (isHov ? colSelHover : colSel);
                    }
                    PaintListSelection(ctx.gfx, r, fill, rtl);
                } else if (gGuiRoundedPopups && (isPrs || isHov)) {
                    PaintListHover(ctx.gfx, r, isPrs ? colPressed : colHover);
                }
                Rect rt = r;
                rt.SubLR(padX, 0);
                ctx.gfx->DrawText(model->Item(i), rt, gfxTextEllipsis | gfxTextVCenter, font, GetColor(kColListText));
            }
            if (gGuiRoundedPopups && isFocused && showFocusRing && i == selIdx && (!root || !root->focusByMouse)) {
                int rad = 0;
                Rect fr = Win11ListRowRect(r, dpi, &rad);
                if (!fr.IsEmpty()) {
                    GfxPaintWinUIFocusRing(ctx.gfx, fr, rad, lightList, dpi);
                }
            }
        }
        ctx.gfx->PopClip();

        Rect thumb = ThumbRectLocal();
        if (!thumb.IsEmpty()) {
            Color colThumb = GetColor(kColListScrollbar);
            if (colThumb == kColorUnset && !ColorSkipsPaint(colBg)) {
                colThumb = AccentColor(colBg, 60);
            }
            Point orig = ctx.bounds.TL();
            thumb.Offset(orig.x, orig.y);
            if (gGuiRoundedPopups) {
                int w = std::min(thumb.dx, DpiScaleByDpi(dpi, draggingThumb ? 6 : 4));
                int padY = DpiScaleByDpi(dpi, 2);
                Rect r = {thumb.x + ((thumb.dx - w) / 2), thumb.y + padY, w, std::max(w, thumb.dy - (2 * padY))};
                Color strong = gColsEdit[kColEditFrameBottom];
                ctx.gfx->FillRoundedRect(r, w / 2, strong != kColorUnset ? strong : colThumb);
            } else {
                // a slim thumb with a gap on both sides, like an overlay scrollbar
                thumb.SubLR(2, 2);
                ctx.gfx->FillRect(thumb, colThumb);
            }
        }
    }

    // dashed outline while the list has focus; windows 11 draws a per-item focus ring instead
    if (isFocused && showFocusRing && !gGuiRoundedPopups) {
        Rect ring = ctx.bounds;
        ring.SubTB(1, 1);
        ring.SubLR(1, 1);
        Color colRing = GetColor(kColListText);
        if (ColorSkipsPaint(colRing) && !ColorSkipsPaint(colBg)) {
            colRing = AccentColor(colBg, 90);
        }
        if (!ColorSkipsPaint(colRing) && !ring.IsEmpty()) {
            ctx.gfx->DrawDashedRect(ring, colRing);
        }
    }
}

void VirtListBox::OnMouseDown(VirtMouseEvent* ev) {
    Rect thumb = ThumbRectLocal();
    if (!thumb.IsEmpty() && thumb.Contains(ev->pt)) {
        draggingThumb = true;
        dragStartY = ev->ptWindow.y;
        dragStartScrollY = scrollY;
        if (root) {
            root->SetCapture(this);
        }
        ev->didHandle = true;
        return;
    }
    Rect sb = ScrollbarRectLocal();
    if (!sb.IsEmpty() && sb.Contains(ev->pt)) {
        // above / below the thumb: page towards the click
        int dir = (ev->pt.y < thumb.y) ? -1 : 1;
        ScrollBy(dir * UsableDy());
        ev->didHandle = true;
        return;
    }
    int idx = ItemFromPoint(ev->pt);
    if (idx < 0) {
        ev->didHandle = true;
        return;
    }
    if (gGuiRoundedPopups) {
        pressedIdx = idx;
    }
    ApplyClick(idx, ev->isCtrl, ev->isShift);
    ev->didHandle = true;
    return;
}

void VirtListBox::OnMouseMove(VirtMouseEvent* ev) {
    if (!draggingThumb) {
        if (gGuiRoundedPopups) {
            int idx = ItemFromPoint(ev->pt);
            if (idx != hoverIdx) {
                hoverIdx = idx;
                Invalidate();
            }
        }
        return;
    }
    Rect sb = ScrollbarRectLocal();
    Rect thumb = ThumbRectLocal();
    int range = sb.dy - thumb.dy;
    if (range <= 0) {
        ev->didHandle = true;
        return;
    }
    int dy = ev->ptWindow.y - dragStartY;
    ScrollTo(dragStartScrollY + Scale(dy, MaxScrollY(), range));
    ev->didHandle = true;
    return;
}

void VirtListBox::OnMouseLeave() {
    bool changed = false;
    if (hoverIdx != -1) {
        hoverIdx = -1;
        changed = true;
    }
    if (pressedIdx != -1) {
        pressedIdx = -1;
        changed = true;
    }
    if (changed) {
        Invalidate();
    }
}

void VirtListBox::OnMouseUp(VirtMouseEvent* ev) {
    draggingThumb = false;
    if (pressedIdx != -1) {
        pressedIdx = -1;
        Invalidate();
    }
    ev->didHandle = true;
    return;
}

void VirtListBox::OnCaptureLost() {
    draggingThumb = false;
    if (pressedIdx != -1) {
        pressedIdx = -1;
        Invalidate();
    }
}

void VirtListBox::OnMouseWheel(VirtMouseEvent* ev) {
    if (ev->wheelDelta == 0) {
        return;
    }
    int lines = -(ev->wheelDelta * 3) / WHEEL_DELTA;
    if (ScrollBy(lines * GetItemHeight())) {
        ev->didHandle = true;
    }
}

// the rows follow the finger
void VirtListBox::OnPan(VirtMouseEvent* ev) {
    PanByFinger(this, ev);
}

void VirtListBox::OnDoubleClick(VirtMouseEvent* ev) {
    int idx = ItemFromPoint(ev->pt);
    if (idx < 0) {
        return;
    }
    SelectAndNotify(idx);
    onDoubleClick.Call(ev->ptWindow);
    ev->didHandle = true;
    return;
}

void VirtListBox::OnKeyDown(VirtKeyEvent* ev) {
    int n = ItemsCount();
    if (n == 0) {
        return;
    }
    if (multiSelect && ev->vkey == 'A' && ev->isCtrl && !ev->isAlt) {
        SelectAll();
        ev->didHandle = true;
        return;
    }
    if (multiSelect && ev->vkey == VK_SPACE && ev->isCtrl) {
        if (selIdx >= 0) {
            ToggleSelected(selIdx);
            Invalidate();
            onSelectionChanged.Call();
        }
        ev->didHandle = true;
        return;
    }
    int perPage = std::max(UsableDy() / GetItemHeight(), 1);
    int idx = selIdx;
    switch (ev->vkey) {
        case VK_UP:
            idx = (idx < 0) ? 0 : idx - 1;
            break;
        case VK_DOWN:
            idx = (idx < 0) ? 0 : idx + 1;
            break;
        case VK_PRIOR:
            idx = (idx < 0) ? 0 : idx - perPage;
            break;
        case VK_NEXT:
            idx = (idx < 0) ? 0 : idx + perPage;
            break;
        case VK_HOME:
            idx = 0;
            break;
        case VK_END:
            idx = n - 1;
            break;
        default:
            return;
    }
    idx = ClampI(idx, 0, n - 1);
    ApplyNav(idx, ev->isCtrl, ev->isShift);
    ev->didHandle = true;
    return;
}

//--- VirtSplitter

static Kind kindVirtCtrlSplitter = "virtCtrlSplitter";

static const WCHAR* kResizeOverlayClass = L"SplitterResizeOverlayWnd";
static WORD gDotPatternBmp[8] = {0x00aa, 0x0055, 0x00aa, 0x0055, 0x00aa, 0x0055, 0x00aa, 0x0055};

static LRESULT CALLBACK ResizeOverlayWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) {
        return TRUE;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        auto* brush = (HBRUSH)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        if (brush) {
            SetBrushOrgEx(hdc, 0, 0, nullptr);
            HdcFillRect(hdc, ToRect(ps.rcPaint), brush);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void RegisterResizeOverlayClass() {
    static bool registered = false;
    if (registered) {
        return;
    }
    WNDCLASSEX wcex{};
    FillWndClassEx(wcex, kResizeOverlayClass, ResizeOverlayWndProc);
    RegisterClassExW(&wcex);
    registered = true;
}

// The overlay is owned by the top-level window, which takes it down when it
// closes: drop a handle that is gone or now belongs to another window.
static void ForgetDeadOverlay(HWND& overlay, HBRUSH brush) {
    if (!overlay) {
        return;
    }
    if (!IsWindow(overlay) || GetWindowLongPtrW(overlay, GWLP_USERDATA) != (LONG_PTR)brush) {
        overlay = nullptr;
    }
}

VirtSplitter::VirtSplitter() {
    onMouseDown = MkMethod1<VirtSplitter, VirtMouseEvent*, &VirtSplitter::OnMouseDown>(this);
    onMouseUp = MkMethod1<VirtSplitter, VirtMouseEvent*, &VirtSplitter::OnMouseUp>(this);
    onMouseMove = MkMethod1<VirtSplitter, VirtMouseEvent*, &VirtSplitter::OnMouseMove>(this);
    onMouseEnter = MkMethod0<VirtSplitter, &VirtSplitter::OnMouseEnter>(this);
    onMouseLeave = MkMethod0<VirtSplitter, &VirtSplitter::OnMouseLeave>(this);
    onCaptureLost = MkMethod0<VirtSplitter, &VirtSplitter::OnCaptureLost>(this);
    onSetCursor = MkMethod1<VirtSplitter, VirtSetCursorEvent*, &VirtSplitter::OnSetCursor>(this);

    kind = kindVirtCtrlSplitter;
    colorDefaults = gColsSplitter;
    nColors = kColSplitterCount;
    // the mouse belongs to us for the whole drag, wherever it goes
    flags |= vwfCapturesMouse;
}

VirtSplitter::~VirtSplitter() {
    ForgetDeadOverlay(overlayHwnd, brush);
    if (overlayHwnd) {
        DestroyWindow(overlayHwnd);
    }
    DeleteObject(brush);
    DeleteObject(bmp);
}

void VirtSplitter::HideOverlay() {
    ForgetDeadOverlay(overlayHwnd, brush);
    if (overlayHwnd) {
        ShowWindow(overlayHwnd, SW_HIDE);
    }
}

// a thin dotted bar where the split would land, following the cursor
void VirtSplitter::UpdateOverlay() {
    HWND hwnd = GetHwnd();
    if (!hwnd) {
        return;
    }
    if (!bmp) {
        bmp = CreateBitmap(8, 8, 1, 1, gDotPatternBmp);
        brush = CreatePatternBrush(bmp);
    }
    ForgetDeadOverlay(overlayHwnd, brush);
    if (!overlayHwnd) {
        RegisterResizeOverlayClass();
        HWND owner = GetAncestor(hwnd, GA_ROOT);
        DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
        overlayHwnd = CreateWindowExW(exStyle, kResizeOverlayClass, nullptr, WS_POPUP, 0, 0, 0, 0, owner, nullptr,
                                      GetModuleHandleW(nullptr), nullptr);
        if (!overlayHwnd) {
            return;
        }
        SetWindowLongPtrW(overlayHwnd, GWLP_USERDATA, (LONG_PTR)brush);
    }

    // tree coordinates: x = 0 is the left edge, also in an RTL window
    Point pos = HwndGetCursorPos(hwnd);
    UnmirrorRtl(hwnd, pos);
    Rect b = BoundsInWindow();

    Rect r;
    if (type != SplitterType::Horiz) {
        r = {pos.x - 2, b.y, 4, b.dy};
    } else {
        r = {b.x, pos.y - 2, b.dx, 4};
    }
    r = HwndMapLtrClientRectToScreen(hwnd, r);
    SetWindowPos(overlayHwnd, HWND_TOP, r.x, r.y, r.dx, r.dy, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    HwndInvalidate(overlayHwnd, true);
}

Size VirtSplitter::GetIdealSize() {
    Size sz = {bounds.dx, bounds.dy};
    if (thickness > 0) {
        // Vert is a vertical bar between two side-by-side panes, so it's the
        // width that is fixed. The other axis is 0: reporting the current
        // bounds kept the stretched parent from ever shrinking (#6203)
        if (type == SplitterType::Vert) {
            sz = {thickness, 0};
        } else {
            sz = {0, thickness};
        }
    }
    return sz;
}

void VirtSplitter::Paint(VirtPaintCtx& ctx) {
    Color bg = GetColor(kColSplitterBg);
    if (ColorSkipsPaint(bg)) {
        return;
    }
    if (!gGuiRoundedPopups) {
        Color line = AccentColor(bg, 30);
        ctx.gfx->FillRect(ctx.bounds, line);
        return;
    }
    bool light = IsLightColor(bg);
    Color line = BlendOver(light ? kColBlack : kColWhite, bg, light ? 0x0f : 0x15);
    // windows 11: draw a 1px hairline across the bar while keeping full drag width
    Rect r = ctx.bounds;
    ctx.gfx->FillRect(r, bg);
    // a hairline stays 1 px at any DPI
    int lineDx = 1;
    bool vert = type == SplitterType::Vert;
    int len = vert ? r.dx : r.dy;
    int off = (len - lineDx) / 2;
    if (lineSide < 0) {
        off = 0;
    } else if (lineSide > 0) {
        off = len - lineDx;
    }
    if (vert) {
        r = {r.x + off, r.y, lineDx, r.dy};
    } else {
        r = {r.x, r.y + off, r.dx, lineDx};
    }
    ctx.gfx->FillRect(r, line);
}

void VirtSplitter::OnMouseDown(VirtMouseEvent* ev) {
    isDragging = true;
    lastDragPos = {-1, -1};
    if (!isLive) {
        UpdateOverlay();
    }
    ev->didHandle = true;
    return;
}

void VirtSplitter::OnMouseMove(VirtMouseEvent* ev) {
    if (!isDragging) {
        return;
    }
    // SetWindowPos under a still cursor synthesizes WM_MOUSEMOVE; do not
    // relayout unless the cursor actually moved (1px flicker loop).
    HWND hwnd = GetHwnd();
    Point pos = hwnd ? HwndGetCursorPos(hwnd) : Point{-1, -1};
    if (pos == lastDragPos) {
        ev->didHandle = true;
        return;
    }
    lastDragPos = pos;
    MoveEvent mev;
    mev.w = this;
    mev.finishedDragging = false;
    onMove.Call(&mev);
    if (mev.resizeAllowed && !isLive) {
        UpdateOverlay();
    }
    ev->didHandle = true;
}

void VirtSplitter::OnMouseUp(VirtMouseEvent* ev) {
    if (!isDragging) {
        return;
    }
    isDragging = false;
    HideOverlay();
    MoveEvent mev;
    mev.w = this;
    mev.finishedDragging = true;
    onMove.Call(&mev);
    Invalidate();
    ev->didHandle = true;
}

void VirtSplitter::OnCaptureLost() {
    isDragging = false;
    HideOverlay();
}

void VirtSplitter::OnMouseEnter() {
    Invalidate();
}

void VirtSplitter::OnMouseLeave() {
    Invalidate();
}

void VirtSplitter::OnSetCursor(VirtSetCursorEvent* ev) {
    LPWSTR curId = (type == SplitterType::Vert) ? IDC_SIZEWE : IDC_SIZENS;
    if (isDragging) {
        MoveEvent mev;
        mev.w = this;
        mev.finishedDragging = false;
        mev.queryOnly = true;
        // ask the owner whether the current position is allowed, so the cursor
        // can say "no" without moving the panes (a live onMove would relayout
        // on every WM_SETCURSOR and shimmer both sides by a pixel).
        onMove.Call(&mev);
        if (!mev.resizeAllowed) {
            curId = IDC_NO;
        }
    }
    SetCursorCached(curId);
    ev->didHandle = true;
}

//--- VirtCustom

static Kind kindVirtCtrlCustom = "virtCtrlCustom";

VirtCustom::VirtCustom() {
    kind = kindVirtCtrlCustom;
}

VirtCustom::~VirtCustom() = default;

Size VirtCustom::GetIdealSize() {
    return idealSize;
}

void VirtCustom::Paint(VirtPaintCtx& ctx) {
    onPaint.Call(&ctx);
}

//--- VirtText

static Kind kindVirtCtrlText = "virtCtrlText";

// Win32 STATIC/BUTTON prefix: "&Foo" draws as "Foo" with F underlined, "&&" as
// a literal '&'. The first '&X' wins. A trailing '&' is dropped.
struct AccelPrefix {
    Str display;
    int ulOff = -1;
    int ulLen = 0;
};

static AccelPrefix ParseAccelPrefixTemp(Str s) {
    AccelPrefix res;
    if (len(s) == 0) {
        return res;
    }
    if (!str::Contains(s, StrL("&"))) {
        res.display = s;
        return res;
    }
    char* buf = AllocArrayTemp<char>(len(s) + 1);
    int out = 0;
    for (int i = 0; i < len(s); i++) {
        if (s.s[i] != '&') {
            buf[out++] = s.s[i];
            continue;
        }
        if (i + 1 >= len(s)) {
            break;
        }
        if (s.s[i + 1] == '&') {
            buf[out++] = '&';
            i++;
            continue;
        }
        if (res.ulOff < 0) {
            res.ulOff = out;
            int remain = len(s) - (i + 1);
            int n = utf8RuneLen((const u8*)(s.s + i + 1));
            if (n < 1) {
                n = 1;
            }
            res.ulLen = n > remain ? remain : n;
        }
    }
    buf[out] = 0;
    res.display = Str(buf, out);
    return res;
}

// first mnemonic char in a label: "De&fault" => 'f'; "&&" is a literal '&';
// 0 if none
char MnemonicCharInStr(Str s) {
    int n = len(s);
    for (int i = 0; i + 1 < n; i++) {
        if (s.s[i] != '&') {
            continue;
        }
        if (s.s[i + 1] == '&') {
            i++; // "&&" is an escaped '&'
            continue;
        }
        return s.s[i + 1];
    }
    return 0;
}

// cache the "&F" mnemonic of a prefix-enabled text in VirtCtrl::mnemonic.
// Called whenever the text or the prefix flag is set
static void UpdateMnemonic(VirtText* w) {
    w->mnemonic = w->prefix ? MnemonicCharInStr(w->s) : 0;
}

static Str TextToDraw(VirtText* w, AccelPrefix* prefixOut) {
    if (!w->prefix) {
        if (prefixOut) {
            *prefixOut = {};
        }
        return w->s;
    }
    AccelPrefix p = ParseAccelPrefixTemp(w->s);
    if (prefixOut) {
        *prefixOut = p;
    }
    return p.display;
}

VirtText::VirtText(Str str, PlatformFont* f) {
    kind = kindVirtCtrlText;
    colorDefaults = gColsText;
    nColors = kColTextCount;
    s = str::Dup(str);
    font = f;
    flags |= vwfNoHitTest;
}

VirtText::~VirtText() {
    str::Free(s);
}

void VirtText::SetText(Str str) {
    str::ReplaceWithCopy(&s, str);
    sz = {0, 0};
    UpdateMnemonic(this);
}

// all three go through the virtual GetIdealSize(), so a subclass that adds to
// the text's size (a button's textPadding, a section header's gap) is measured
// with it rather than as bare text
Size VirtText::Layout(const Constraints bc) {
    return bc.Constrain(GetIdealSize());
}

int VirtText::MinIntrinsicHeight(int) {
    return GetIdealSize().dy;
}

int VirtText::MinIntrinsicWidth(int) {
    return GetIdealSize().dx;
}

Size VirtText::GetIdealSize() {
    Size res = GetIdealSize(false);
    res.dx += padding.left + padding.right;
    res.dy += padding.top + padding.bottom;
    return res;
}

// the size of the text itself, without padding. Paint() draws into the content
// rect, which is already deflated by it
Size VirtText::GetIdealSize(bool onlyIfEmpty) {
    if (onlyIfEmpty && !sz.IsEmpty()) {
        return sz;
    }
    if (len(s) == 0) {
        // empty still occupies a line so a later SetText() paints into a real box
        // (the find-bar status starts empty and is filled when a search runs)
        sz = {0, PlatformFontLineHeight(font)};
        return sz;
    }
    sz = PlatformFontMeasureText(font, TextToDraw(this, nullptr));
    return sz;
}

void VirtText::Paint(VirtPaintCtx& ctx) {
    PaintText(ctx, GetColor(kColText));
}

// the drawing, in a color the caller picks: a VirtButton paints its label in
// the disabled color without having to swap a field
void VirtText::PaintText(VirtPaintCtx& ctx, Color textColor) {
    Rect r = ctx.content;
    if (r.IsEmpty()) {
        return;
    }
    u32 fmt = 0;
    if (pathEllipsis) {
        fmt |= gfxTextPathEllipsis | gfxTextVCenter;
    } else if (ellipsis) {
        fmt |= gfxTextEllipsis | gfxTextVCenter;
    }
    if (isRtl) {
        fmt |= gfxTextRtl;
    }
    switch (align) {
        case VirtTextAlign::Center:
            fmt |= gfxTextCenter | gfxTextVCenter;
            break;
        case VirtTextAlign::Right:
            fmt |= gfxTextRight;
            break;
        case VirtTextAlign::Left:
            break;
    }
    AccelPrefix pref;
    Str draw = TextToDraw(this, &pref);
    ctx.gfx->DrawText(draw, r, fmt, font, textColor);
    if (pref.ulOff >= 0 && pref.ulLen > 0 && len(draw) > 0) {
        Size full = ctx.gfx->MeasureText(draw, font);
        Size before = pref.ulOff > 0 ? ctx.gfx->MeasureText(Str(draw.s, pref.ulOff), font) : Size{};
        int chLen = pref.ulLen;
        if (pref.ulOff + chLen > len(draw)) {
            chLen = len(draw) - pref.ulOff;
        }
        Size ch = chLen > 0 ? ctx.gfx->MeasureText(Str(draw.s + pref.ulOff, chLen), font) : Size{};
        int textX = r.x;
        if (fmt & gfxTextCenter) {
            textX = r.x + ((r.dx - full.dx) / 2);
        } else if (fmt & gfxTextRight) {
            textX = r.x + r.dx - full.dx;
        }
        int ulX = textX + before.dx;
        if (isRtl) {
            Size fromAccel = ctx.gfx->MeasureText(Str(draw.s + pref.ulOff, len(draw) - pref.ulOff), font);
            ulX = textX + full.dx - fromAccel.dx;
        }
        int textY = r.y;
        if (fmt & gfxTextVCenter) {
            textY = r.y + ((r.dy - full.dy) / 2);
        }
        int ulY = textY + full.dy + underlineOffsetY - 1;
        ctx.gfx->DrawLine({ulX, ulY, ch.dx, 0}, textColor);
    }
    if (withUnderline) {
        GetIdealSize(true);
        Rect lineRect = {r.x, r.y + sz.dy + underlineOffsetY, sz.dx, 0};
        Color col = underlineColor == kColorUnset ? textColor : underlineColor;
        ctx.gfx->DrawLine(lineRect, col);
    }
}

VirtText* NewVirtText(const VirtTextArgs& args) {
    auto* w = new VirtText(args.s, args.font);
    if (args.textColor != kColorUnset) {
        w->SetColor(kColText, args.textColor);
    }
    w->align = args.align;
    w->withUnderline = args.withUnderline;
    w->isRtl = args.isRtl;
    w->ellipsis = args.ellipsis;
    w->pathEllipsis = args.pathEllipsis;
    w->prefix = args.prefix;
    UpdateMnemonic(w);
    w->underlineOffsetY = args.underlineOffsetY;
    w->padding = args.padding;
    return w;
}

//--- VirtLink

static Kind kindVirtCtrlLink = "virtCtrlLink";

VirtLink::VirtLink(Str str, PlatformFont* f) : VirtText(str, f) {
    cursor = CursorId::Hand;

    kind = kindVirtCtrlLink;
    // same slots as VirtText, but a link is drawn in the link color
    colorDefaults = gColsLink;
    flags &= ~vwfNoHitTest;
}

VirtLink::~VirtLink() {
    str::Free(target);
}

void VirtLink::SetTarget(Str s2) {
    str::ReplaceWithCopy(&target, s2);
}

//--- VirtButton

static Kind kindVirtCtrlButton = "virtCtrlButton";

VirtButton::VirtButton(Str str, PlatformFont* f) : VirtText(str, f) {
    onMouseEnter = MkMethod0<VirtButton, &VirtButton::OnMouseEnter>(this);
    onMouseLeave = MkMethod0<VirtButton, &VirtButton::OnMouseLeave>(this);
    onKeyDown = MkMethod1<VirtButton, VirtKeyEvent*, &VirtButton::OnKeyDown>(this);
    cursor = CursorId::Hand;

    kind = kindVirtCtrlButton;
    colorDefaults = gColsBtn;
    nColors = kColBtnCount;
    flags &= ~vwfNoHitTest;
    flags |= vwfFocusable;
    align = VirtTextAlign::Center;
    prefix = true;
    UpdateMnemonic(this);
}

VirtButton::~VirtButton() = default;

bool VirtButton::IsDefault() const {
    return isDefault;
}

// a default button takes the stronger of the two button palettes. A caller that
// pointed us at a palette of its own (the toolbar's) keeps it
void VirtButton::SetIsDefault(bool v) {
    isDefault = v;
    if (colorDefaults == gColsBtn || colorDefaults == gColsBtnDefault) {
        colorDefaults = v ? gColsBtnDefault : gColsBtn;
    }
}

Size VirtButton::GetIdealSize() {
    Size s2 = VirtText::GetIdealSize();
    return {s2.dx + textPadding.left + textPadding.right, s2.dy + textPadding.top + textPadding.bottom};
}

// Disabled labels are muted, then lifted if they would vanish into `bg`.
Color VirtButton::TextColor(Color bg) const {
    Color textCol = GetColor(kColBtnText);
    if (HasFlag(vwfEnabled)) {
        return textCol;
    }
    Color disabled = GetColor(kColBtnTextDisabled);
    if (disabled != kColorUnset) {
        textCol = disabled;
    }
    return EnsureContrast(textCol, bg);
}

static Rect ApplyFillInset(const Rect& bounds, const Insets& inset) {
    Rect r = bounds;
    r.SubTB(inset.top, inset.bottom);
    r.SubLR(inset.left, inset.right);
    return r.IsEmpty() ? bounds : r;
}

void VirtButton::Paint(VirtPaintCtx& ctx) {
    bool isEnabled = HasFlag(vwfEnabled);
    bool isPressed = isEnabled && HasFlag(vwfPressed);
    Color baseBg = GetColor(kColBtnBg);
    Color bg = GetColor((isEnabled && HasFlag(vwfHovered)) ? kColBtnBgHover : kColBtnBg);
    Color borderCol = GetColor(kColBtnBorder);
    int radius = cornerRadius;
    int btnDpi = GetHwnd() ? DpiGetForHwnd(GetHwnd()) : 96;
    if (radius == 0 && gGuiRoundedPopups) {
        constexpr int kWin11BtnRadius = 4;
        radius = DpiScaleByDpi(btnDpi, kWin11BtnRadius);
    }
    Color surface = gColsWin[kColWinBg];
    bool lightSurface = IsLightColor(surface);
    bool win11Button = gGuiRoundedPopups && radius > 0;
    bool isSubtle = ColorSkipsPaint(borderCol) && ColorSkipsPaint(baseBg);
    bool isAccent = win11Button && !isSubtle && gColBtnAccentFill != kColorUnset && baseBg == gColBtnAccentFill;
    Rect fillRect = ApplyFillInset(ctx.bounds, fillInset);
    if (win11Button) {
        if (isSubtle) {
            Color hoverBg = GetColor(kColBtnBgHover);
            if (isPressed && !ColorSkipsPaint(hoverBg)) {
                bg = BlendOver(lightSurface ? kColBlack : kColWhite, surface, lightSurface ? 0x06 : 0x0a);
            }
            ctx.gfx->FillRoundedRect(fillRect, radius, bg, kColorTransparent);
        } else if (ColorSkipsPaint(borderCol)) {
            if (isPressed) {
                bg = BlendOver(lightSurface ? kColBlack : kColWhite, baseBg, lightSurface ? 0x06 : 0x0a);
            }
            ctx.gfx->FillRoundedRect(fillRect, radius, bg, kColorTransparent);
        } else {
            if (!isEnabled) {
                if (isAccent) {
                    bg = lightSurface ? BlendOver(kColBlack, surface, 0x37) : BlendOver(kColWhite, surface, 0x28);
                } else {
                    bg = lightSurface ? BlendOver(MkGray(0xf9), surface, 0x4d) : BlendOver(kColWhite, surface, 0x0b);
                }
            } else if (isPressed) {
                if (isAccent) {
                    bg = BlendOver(gColBtnAccentFill, surface, 0xcc);
                } else {
                    bg = lightSurface ? BlendOver(MkGray(0xf9), surface, 0x4d) : BlendOver(kColWhite, surface, 0x08);
                }
            }
            GfxPaintWinUIElevationBox(ctx.gfx, fillRect, radius, bg, lightSurface, isAccent, isPressed || !isEnabled,
                                      btnDpi);
        }
        borderCol = kColorUnset;
    } else if (radius > 0) {
        Color border = ColorSkipsPaint(borderCol) ? kColorTransparent : borderCol;
        ctx.gfx->FillRoundedRect(fillRect, radius, bg, border);
        borderCol = kColorUnset;
    } else {
        ctx.gfx->FillRect(ctx.bounds, bg);
    }
    if (!ColorSkipsPaint(borderCol)) {
        Rect b = ctx.bounds;
        ctx.gfx->FillRect({b.x, b.y, b.dx, 1}, borderCol);
        ctx.gfx->FillRect({b.x, b.Bottom() - 1, b.dx, 1}, borderCol);
        ctx.gfx->FillRect({b.x, b.y, 1, b.dy}, borderCol);
        ctx.gfx->FillRect({b.Right() - 1, b.y, 1, b.dy}, borderCol);
    }
    Rect r = ctx.content;
    r.SubTB(textPadding.top, textPadding.bottom);
    r.SubLR(textPadding.left, textPadding.right);
    VirtPaintCtx c2 = ctx;
    c2.content = r;
    Color textCol = TextColor(bg);
    if (win11Button && !isEnabled && isAccent) {
        Color over = ColorSkipsPaint(bg) ? surface : bg;
        textCol = lightSurface ? kColWhite : BlendOver(kColWhite, over, 0x87);
    } else if (win11Button && isPressed && textCol != kColorUnset) {
        Color over = ColorSkipsPaint(bg) ? surface : bg;
        if (isAccent) {
            textCol = lightSurface ? BlendOver(kColWhite, over, 0xb3) : BlendOver(kColBlack, over, 0x80);
        } else {
            textCol = BlendOver(textCol, over, lightSurface ? 0x9e : 0xc5);
        }
    }
    PaintText(c2, textCol);

    if (HasFlag(vwfFocused) && radius > 0 && gGuiRoundedPopups) {
        if (!root || !root->focusByMouse) {
            Rect fr = ctx.bounds;
            fr.SubTB(fillInset.top, fillInset.bottom);
            fr.SubLR(fillInset.left, fillInset.right);
            if (!fr.IsEmpty()) {
                GfxPaintWinUIFocusRing(ctx.gfx, fr, radius, lightSurface, btnDpi);
            }
        }
        return;
    }
    if (HasFlag(vwfFocused)) {
        // focus ring, just inside the border
        Rect b = ctx.bounds;
        b.SubTB(2, 2);
        b.SubLR(2, 2);
        Color col = (textCol != kColorUnset) ? textCol : borderCol;
        if (col != kColorUnset && !b.IsEmpty()) {
            ctx.gfx->FillRect({b.x, b.y, b.dx, 1}, col);
            ctx.gfx->FillRect({b.x, b.Bottom() - 1, b.dx, 1}, col);
            ctx.gfx->FillRect({b.x, b.y, 1, b.dy}, col);
            ctx.gfx->FillRect({b.Right() - 1, b.y, 1, b.dy}, col);
        }
    }
}

// fire onClick as if the button was pressed (keyboard or WindowBase Enter)
bool VirtButton::Click() {
    if (!IsVisible() || !HasFlag(vwfEnabled) || !onClick.IsValid()) {
        return false;
    }
    VirtMouseEvent me;
    me.target = this;
    me.hit = this;
    me.pt = {bounds.dx / 2, bounds.dy / 2};
    Point orig = OriginInWindow();
    me.ptWindow = {orig.x + me.pt.x, orig.y + me.pt.y};
    onClick.Call(&me);
    return true;
}

// Enter / Space press the button, like a win32 one
void VirtButton::OnKeyDown(VirtKeyEvent* ev) {
    bool isPress = (ev->vkey == VK_RETURN) || (ev->vkey == VK_SPACE);
    if (!isPress) {
        return;
    }
    if (Click()) {
        ev->didHandle = true;
    }
}

void VirtButton::OnMouseEnter() {
    Invalidate();
}

void VirtButton::OnMouseLeave() {
    Invalidate();
}

//--- VirtIconButton

static Kind kindVirtCtrlIconButton = "virtCtrlIconButton";

VirtIconButton::VirtIconButton() {
    onMouseEnter = MkMethod0<VirtIconButton, &VirtIconButton::OnMouseEnter>(this);
    onMouseLeave = MkMethod0<VirtIconButton, &VirtIconButton::OnMouseLeave>(this);
    onMouseMove = MkMethod1<VirtIconButton, VirtMouseEvent*, &VirtIconButton::OnMouseMove>(this);
    cursor = CursorId::Hand;

    kind = kindVirtCtrlIconButton;
    colorDefaults = gColsIconBtn;
    nColors = kColIconBtnCount;
}

int VirtIconButton::DropdownDx() const {
    return hasDropdown ? DpiScale(12) : 0;
}

Size VirtIconButton::GetIdealSize() {
    Size sz;
    if (pixmap) {
        sz = {pixmap->width, pixmap->height};
    }
    sz.dx += padding.left + padding.right;
    sz.dy += padding.top + padding.bottom;
    sz.dx += DropdownDx();
    return sz;
}

static void FillHighlight(Gfx* gfx, const Rect& r, int radius, Color col) {
    if (radius > 0) {
        gfx->FillRoundedRect(r, radius, col);
    } else {
        gfx->FillRect(r, col);
    }
}

void VirtIconButton::Paint(VirtPaintCtx& ctx) {
    bool enabled = IsEnabled();
    int dropDx = DropdownDx();
    Rect hiBounds = ApplyFillInset(ctx.bounds, fillInset);
    Rect action = hiBounds;
    Rect drop = hiBounds;
    if (dropDx > 0) {
        action.dx -= dropDx;
        drop.x = hiBounds.Right() - dropDx;
        drop.dx = dropDx;
    }
    Color bgSel = GetColor(kColIconBtnBgSelected);
    // a disabled button's last checked state is leftover (e.g. Fit Single Page
    // after switching to the home page); don't paint it as selected
    Color accent = gColsEdit[kColEditFocusLine];
    bool underline = accentUnderline && accent != kColorUnset;
    HWND hwnd = GetHwnd();
    int dpi = hwnd ? DpiGetForHwnd(hwnd) : DpiGet();
    int rad = (gGuiRoundedPopups && cornerRadius == 0) ? DpiScaleByDpi(dpi, 4) : cornerRadius;
    Color bgHover = GetColor(kColIconBtnBgHover);
    bool isHovered = enabled && HasFlag(vwfHovered);
    bool isPressed = enabled && HasFlag(vwfPressed);
    if (gGuiRoundedPopups) {
        Color surface = gColsWin[kColWinBg];
        bool lightSurface = ColorSkipsPaint(surface) ? true : IsLightColor(surface);
        // move pressed fill back toward surface to match WinUI SubtleFillColorTertiary
        Color bgPressed = ColorSkipsPaint(bgHover)
                              ? kColorUnset
                              : BlendOver(lightSurface ? kColWhite : kColBlack, bgHover, lightSurface ? 0x38 : 0x1c);
        bool onDrop = dropDx > 0 && hoverOnDropdown;
        if (isSelected && enabled && bgSel != kColorUnset && !underline && (onDrop || (!isPressed && !isHovered))) {
            FillHighlight(ctx.gfx, action, rad, bgSel);
        }
        if (isPressed && bgPressed != kColorUnset) {
            Rect hi = onDrop ? drop : action;
            FillHighlight(ctx.gfx, hi, rad, bgPressed);
        } else if (isHovered && bgHover != kColorUnset) {
            Rect hi = onDrop ? drop : action;
            bool onSelectedAction = isSelected && !underline && !onDrop;
            FillHighlight(ctx.gfx, hi, rad, onSelectedAction && bgPressed != kColorUnset ? bgPressed : bgHover);
        }
    } else {
        if (isSelected && enabled && bgSel != kColorUnset && !underline) {
            FillHighlight(ctx.gfx, action, cornerRadius, bgSel);
        }
        if (isHovered && bgHover != kColorUnset) {
            Rect hi = (dropDx > 0 && hoverOnDropdown) ? drop : action;
            FillHighlight(ctx.gfx, hi, cornerRadius, bgHover);
        }
    }
    if (isSelected && enabled && underline) {
        // short rounded accent bar centered under the icon
        int pillDy = std::max(DpiScaleByDpi(dpi, 3), 2);
        int pillDx = std::min(DpiScaleByDpi(dpi, 14), action.dx - DpiScaleByDpi(dpi, 6));
        if (pillDx > 0) {
            Rect pill = {action.x + ((action.dx - pillDx) / 2), action.Bottom() - pillDy, pillDx, pillDy};
            ctx.gfx->FillRoundedRect(pill, pillDy / 2, accent);
        }
    }
    Pixmap* px = (!enabled && pixmapDisabled) ? pixmapDisabled : pixmap;
    Rect r = ctx.content;
    if (px) {
        // pixmap size, not GetIdealSize(): that includes padding and a stretched
        // blit falls back to an opaque copy, which paints the transparent fringe black
        Size s2 = {px->width, px->height};
        int iconDx = r.dx - dropDx;
        int x = r.x + ((iconDx - s2.dx) / 2);
        int y = r.y + ((r.dy - s2.dy) / 2);
        ctx.gfx->DrawPixmap(px, {x, y, s2.dx, s2.dy});
    }
    if (dropDx > 0) {
        Color col = GetColor(enabled ? kColIconBtnChevron : kColIconBtnChevronDisabled);
        if (col == kColorUnset) {
            col = MkGray(enabled ? 0x40 : 0x90);
        }
        if (gGuiRoundedPopups) {
            // WinUI's ChevronDown, on the icon's center line: the ▾ below sits in
            // the lower half of its text cell, so it lands under the middle
            int half = std::max(DpiScaleByDpi(dpi, 4), 3);
            int cx = drop.x + (drop.dx / 2);
            int cy = r.y + (r.dy / 2);
            int top = cy - (half / 2);
            float w = 1.25f * (float)dpi / 96.f;
            ctx.gfx->DrawLineAA({cx - half, top}, {cx, top + half}, col, w);
            ctx.gfx->DrawLineAA({cx, top + half}, {cx + half, top}, col, w);
        } else {
            // Segoe UI U+25BE (▾): same small filled triangle as the Win32
            // TBSTYLE_EX_DRAWDDARROWS glyph
            float pt = 14.f * (float)DpiGet() / 96.f;
            PlatformFont* font = GetPlatformFont(StrL("Segoe UI"), pt, PlatformFontStyle::Regular);
            ctx.gfx->DrawText(StrL("\xE2\x96\xBE"), drop, gfxTextCenter | gfxTextVCenter, font, col);
        }
    }
    if (gGuiRoundedPopups && HasFlag(vwfFocused) && (!root || !root->focusByMouse)) {
        Color surface = gColsWin[kColWinBg];
        bool lightSurface = ColorSkipsPaint(surface) ? true : IsLightColor(surface);
        GfxPaintWinUIFocusRing(ctx.gfx, hiBounds, rad, lightSurface, dpi);
    }
}

void VirtIconButton::OnMouseEnter() {
    Invalidate();
}

void VirtIconButton::OnMouseLeave() {
    hoverOnDropdown = false;
    Invalidate();
}

void VirtIconButton::OnMouseMove(VirtMouseEvent* ev) {
    if (!hasDropdown) {
        return;
    }
    bool onDrop = ev->pt.x >= bounds.dx - fillInset.right - DropdownDx();
    if (onDrop == hoverOnDropdown) {
        return;
    }
    hoverOnDropdown = onDrop;
    Invalidate();
}

//--- VirtCloseButton

static Kind kindVirtCtrlCloseButton = "virtCtrlCloseButton";

VirtCloseButton::VirtCloseButton() {
    onMouseEnter = MkMethod0<VirtCloseButton, &VirtCloseButton::OnMouseEnter>(this);
    onMouseLeave = MkMethod0<VirtCloseButton, &VirtCloseButton::OnMouseLeave>(this);
    cursor = CursorId::Hand;

    kind = kindVirtCtrlCloseButton;
    colorDefaults = gColsCloseBtn;
    nColors = kColCloseCount;
}

Size VirtCloseButton::GetIdealSize() {
    return idealSize;
}

void VirtCloseButton::Paint(VirtPaintCtx& ctx) {
    bool isHover = HasFlag(vwfHovered);
    // the glyph goes in the content rect, so padding makes the hit area bigger
    // than the ✕ itself (the tab bar's close gutter)
    Rect r = ctx.content;
    Gfx* gfx = ctx.gfx;
    // the tree paints into an unmirrored buffer that is flipped as a whole for a
    // right-to-left window, so the glyph is placed as if it had been mirrored
    HWND hwnd = GetHwnd();
    int mirrorDx = HwndIsRtl(hwnd) ? HwndClientRect(hwnd).dx : 0;

    if (!gGuiRoundedPopups) {
        // the classic themes keep the original glyph, pixel for pixel
        auto mirrorX0 = [mirrorDx](int x) { return mirrorDx ? mirrorDx - x : x; };
        u8 a0 = (withCircle && !isHover) ? 215 : 255;
        Color circle0 = GetColor(isHover ? kColCloseCircleHover : kColCloseCircle);
        if (isHover || withCircle) {
            Rect er = r;
            if (mirrorDx) {
                er.x = mirrorX0(r.x + r.dx - 1);
            }
            gfx->FillEllipse(er, circle0, a0);
        }
        Color xcol0 = GetColor(isHover ? kColCloseXHover : kColCloseX);
        int pad = r.dx / 3;
        gfx->DrawLineAA({mirrorX0(r.x + pad), r.y + pad}, {mirrorX0(r.x + r.dx - pad), r.y + r.dy - pad}, xcol0, 2.0f,
                        a0);
        gfx->DrawLineAA({mirrorX0(r.x + r.dx - pad), r.y + pad}, {mirrorX0(r.x + pad), r.y + r.dy - pad}, xcol0, 2.0f,
                        a0);
        return;
    }

    // pixel column x after the buffer is flipped
    auto mirrorX = [mirrorDx](int x) { return mirrorDx ? mirrorDx - 1 - x : x; };

    // the circle (or square) and the ✕ share one center, on a whole pixel: an
    // odd-sized box, whose middle pixel it is. FillEllipse() covers the pixels
    // x .. x + dx - 1, so an even size would put the circle's center half a
    // pixel off the ✕'s
    Rect g = r;
    if (g.dx > 1 && (g.dx % 2) == 0) {
        g.dx--;
    }
    if (g.dy > 1 && (g.dy % 2) == 0) {
        g.dy--;
    }
    int cx = g.x + ((g.dx - 1) / 2);
    int cy = g.y + ((g.dy - 1) / 2);
    auto drawX = [&](int arm, Color col, float width, u8 alpha) {
        gfx->DrawLineAA({mirrorX(cx - arm), cy - arm}, {mirrorX(cx + arm), cy + arm}, col, width, alpha);
        gfx->DrawLineAA({mirrorX(cx + arm), cy - arm}, {mirrorX(cx - arm), cy + arm}, col, width, alpha);
    };

    if (!withCircle) {
        // WinUI SubtleButton: rounded square behind a ✕ (default radius 4 DIPs)
        int dpi = hwnd ? DpiGetForHwnd(hwnd) : DpiGet();
        int rad = subtleRadius > 0 ? subtleRadius : DpiScaleByDpi(dpi, 4);
        bool isPressed = HasFlag(vwfPressed);
        if (isHover || isPressed) {
            Color bgFill = gColsIconBtn[kColIconBtnBgHover];
            if (isPressed && !ColorSkipsPaint(gColsWin[kColWinBg])) {
                Color surface = gColsWin[kColWinBg];
                bool light = IsLightColor(surface);
                bgFill = BlendOver(light ? MkRgb(0, 0, 0) : MkRgb(255, 255, 255), surface, light ? 0x06 : 0x0a);
            }
            int half = ((g.dx - 1) / 2) + DpiScaleByDpi(dpi, 4);
            // cut evenly where the bounds are tight, so it stays centered on the ✕.
            // An even size: anti-aliased lines through pixel cx are centered on its
            // left edge, half a pixel before the middle of the pixel a fill covers
            Rect b = ctx.bounds;
            int insetY = b.dy > 4 ? 1 : 0;
            int halfX = std::min({half, cx - b.x, b.Right() - cx});
            int halfY = std::max(0, std::min({half, cy - (b.y + insetY), (b.Bottom() - insetY) - cy}));
            Rect hr = {cx - halfX, cy - halfY, 2 * halfX, 2 * halfY};
            if (mirrorDx) {
                hr.x = mirrorX(hr.x + hr.dx - 1);
            }
            if (bgFill != kColorUnset && !hr.IsEmpty()) {
                gfx->FillRoundedRect(hr, rad, bgFill);
            }
        }
        float w = 1.25f * (float)dpi / 96.f;
        Color xcol = GetColor(kColCloseX);
        if (isHover && !isPressed && !ColorSkipsPaint(gColsWin[kColWinText])) {
            xcol = gColsWin[kColWinText];
        }
        drawX(std::max(2, (g.dx + 2) / 5), xcol, w, 255);
        return;
    }

    // slightly translucent when it sits on content it doesn't own
    u8 a = (withCircle && !isHover) ? 215 : 255;
    Color circle = GetColor(isHover ? kColCloseCircleHover : kColCloseCircle);
    if (isHover || withCircle) {
        Rect er = g;
        if (mirrorDx) {
            er.x = mirrorX(g.x + g.dx - 1);
        }
        gfx->FillEllipse(er, circle, a);
    }

    Color xcol = GetColor(isHover ? kColCloseXHover : kColCloseX);
    drawX(std::max(2, (g.dx + 3) / 6), xcol, 2.0f, a);
}

void VirtCloseButton::OnMouseEnter() {
    Invalidate();
}

void VirtCloseButton::OnMouseLeave() {
    Invalidate();
}

//--- LabelWithClose

// what the old LabelWithCloseWnd custom control used, kept so the panels look
// the same: a 16x16 ✕ with a bit of air around the text
constexpr int kLabelPad = 2;
constexpr int kCloseBtnDx = 16;
constexpr int kCloseBtnGapDx = 8;
constexpr int kCloseBtnWin11Dx = 28;

// Scale a panel header's ✕ for this window's DPI.
void ApplyCloseButtonDpi(VirtCloseButton* closeBtn, int dpi) {
    if (!closeBtn || dpi <= 0) {
        return;
    }
    if (gGuiRoundedPopups) {
        // the Windows 11 look: WinUI's subtle button, as big as the sidebar's
        // view icons (16 + 2 * 6), with a 12 DIP x and rounded subtle hover square
        int d = DpiScaleByDpi(dpi, kCloseBtnWin11Dx);
        closeBtn->padding = Insets{};
        closeBtn->idealSize = {d, d};
        closeBtn->subtleRadius = DpiScaleByDpi(dpi, 4);
        return;
    }
    closeBtn->subtleRadius = 0;
    int pad = DpiScaleByDpi(dpi, kLabelPad);
    int btnDx = DpiScaleByDpi(dpi, kCloseBtnDx);
    int gap = DpiScaleByDpi(dpi, kCloseBtnGapDx);
    // the padding is part of the ideal size, so it enlarges the hit area
    // without shrinking the ✕ itself
    closeBtn->padding = Insets{0, pad, 0, gap};
    closeBtn->idealSize = {btnDx + pad + gap, btnDx};
}

// Scale the header ✕ and label padding for this window's DPI.
void ApplyLabelWithCloseDpi(VirtText* label, VirtCloseButton* closeBtn, int dpi) {
    if (!label || !closeBtn || dpi <= 0) {
        return;
    }
    int pad = DpiScaleByDpi(dpi, kLabelPad);
    label->padding = Insets{pad, pad, pad, pad};
    ApplyCloseButtonDpi(closeBtn, dpi);
}

LabelWithClose NewLabelWithClose(HWND hwnd, PlatformFont* font, const VirtMouseHandler& onClose) {
    int dpi = DpiGetForHwnd(hwnd);
    if (dpi <= 0) {
        dpi = DpiGet();
    }
    auto* label = NewVirtText({
        .font = font,
        .isRtl = HwndIsRtl(hwnd),
        .ellipsis = true,
    });

    auto* closeBtn = new VirtCloseButton();
    closeBtn->onClick = onClose;
    ApplyLabelWithCloseDpi(label, closeBtn, dpi);

    auto* box = new HBox();
    box->alignMain = MainAxisAlign::MainStart;
    box->alignCross = CrossAxisAlign::CrossCenter;
    // the label takes whatever is left, so the ✕ stays at the right edge; a
    // label too long for the panel is ellipsized rather than run under it
    box->AddChild(label, 1);
    box->AddChild(closeBtn);

    LabelWithClose res;
    res.box = box;
    res.label = label;
    res.closeBtn = closeBtn;
    return res;
}

//--- VirtImage

static Kind kindVirtCtrlImage = "virtCtrlImage";

// scale src down (never up) to fit dst, centered
Rect FitSizeInRect(Size src, Rect dst) {
    if (src.dx <= 0 || src.dy <= 0) {
        return dst;
    }
    int dx = src.dx;
    int dy = src.dy;
    if (dx > dst.dx) {
        dy = Scale(dy, dst.dx, dx);
        dx = dst.dx;
    }
    if (dy > dst.dy) {
        dx = Scale(dx, dst.dy, dy);
        dy = dst.dy;
    }
    int x = dst.x + ((dst.dx - dx) / 2);
    int y = dst.y + ((dst.dy - dy) / 2);
    return {x, y, dx, dy};
}

VirtImage::VirtImage() {
    kind = kindVirtCtrlImage;
    flags |= vwfNoHitTest;
}

VirtImage::~VirtImage() = default;

Size VirtImage::GetIdealSize() {
    if (!pixmap) {
        return {0, 0};
    }
    return {pixmap->width, pixmap->height};
}

void VirtImage::Paint(VirtPaintCtx& ctx) {
    if (!pixmap) {
        return;
    }
    Size sz2 = GetIdealSize();
    Rect r = ctx.content;
    if (fitToBounds) {
        r = FitSizeInRect(sz2, r);
    } else {
        r.dx = sz2.dx;
        r.dy = sz2.dy;
    }
    ctx.gfx->DrawPixmap(pixmap, r);
}

//--- VirtLine

static Kind kindVirtCtrlLine = "virtCtrlLine";

VirtLine::VirtLine() {
    kind = kindVirtCtrlLine;
    colorDefaults = gColsLine;
    nColors = kColLineCount;
    flags |= vwfNoHitTest;
}

VirtLine::~VirtLine() = default;

Size VirtLine::GetIdealSize() {
    if (isVertical) {
        return {thickness, 0};
    }
    return {0, thickness};
}

void VirtLine::Paint(VirtPaintCtx& ctx) {
    Rect r = ctx.content;
    if (isVertical) {
        r.dx = thickness;
    } else {
        r.dy = thickness;
    }
    ctx.gfx->FillRect(r, GetColor(kColLineFg));
}

//--- VirtCard

static Kind kindVirtCtrlCard = "virtCtrlCard";

VirtCard::VirtCard() {
    kind = kindVirtCtrlCard;
    flags |= vwfNoHitTest;
}

VirtCard::~VirtCard() = default;

// sized by its layout (an Overlay under the card's content)
Size VirtCard::GetIdealSize() {
    return {0, 0};
}

// card fill: white at 70% over light or 5% over dark
Color VirtCardFillColor(Color bg) {
    bool light = IsLightColor(bg);
    return BlendOver(MkRgb(255, 255, 255), bg, light ? 0xb3 : 0x0d);
}

// CardStrokeColorDefault: black at 6% (light) or 10% (dark), around the fill
Color VirtCardStrokeColor(Color bg) {
    bool light = IsLightColor(bg);
    return BlendOver(MkRgb(0, 0, 0), bg, light ? 0x0f : 0x19);
}

void VirtCard::Paint(VirtPaintCtx& ctx) {
    if (!gGuiRoundedPopups || ctx.bounds.IsEmpty()) {
        return;
    }
    Color bg = gColsWin[kColWinBg];
    HWND hwnd = GetHwnd();
    int r = DpiScaleByDpi(hwnd ? DpiGetForHwnd(hwnd) : 96, radius);
    Color f = fill != kColorUnset ? fill : VirtCardFillColor(bg);
    Color s = stroke != kColorUnset ? stroke : VirtCardStrokeColor(bg);
    ctx.gfx->FillRoundedRect(ctx.bounds, r, f, s);
}

Color VirtSurfaceColorAt(VirtRoot* root, Rect rWindow) {
    if (!root || !gGuiRoundedPopups || rWindow.IsEmpty()) {
        return kColorUnset;
    }
    for (VirtCtrl* w : root->tops) {
        if (!IsVirtCtrlOfKind(w, kindVirtCtrlCard) || !w->IsVisible()) {
            continue;
        }
        Rect b = w->BoundsInWindow();
        if (!b.IsEmpty() && b.Intersect(rWindow) == rWindow) {
            Color fill = ((VirtCard*)w)->fill;
            return fill != kColorUnset ? fill : VirtCardFillColor(gColsWin[kColWinBg]);
        }
    }
    return kColorUnset;
}

//--- VirtSlider

static Kind kindVirtCtrlSlider = "virtCtrlSlider";

VirtSlider::VirtSlider() {
    kind = kindVirtCtrlSlider;
    colorDefaults = gColsSlider;
    nColors = kColSliderCount;
    flags |= vwfCapturesMouse | vwfFocusable;
    cursor = CursorId::Hand;
    onKeyDown = MkMethod1<VirtSlider, VirtKeyEvent*, &VirtSlider::OnKeyDown>(this);
    onMouseDown = MkMethod1<VirtSlider, VirtMouseEvent*, &VirtSlider::OnMouseDown>(this);
    onMouseMove = MkMethod1<VirtSlider, VirtMouseEvent*, &VirtSlider::OnMouseMove>(this);
    onMouseUp = MkMethod1<VirtSlider, VirtMouseEvent*, &VirtSlider::OnMouseUp>(this);
    onMouseWheel = MkMethod1<VirtSlider, VirtMouseEvent*, &VirtSlider::OnMouseWheel>(this);
    onMouseEnter = MkMethod0<VirtSlider, &VirtSlider::OnMouseEnter>(this);
    onMouseLeave = MkMethod0<VirtSlider, &VirtSlider::OnMouseLeave>(this);
    onCaptureLost = MkMethod0<VirtSlider, &VirtSlider::OnCaptureLost>(this);
}

VirtSlider::~VirtSlider() = default;

int VirtSlider::ThumbRadius() const {
    HWND hwnd = GetHwnd();
    int dpi = hwnd ? DpiGetForHwnd(hwnd) : 96;
    if (gGuiRoundedPopups) {
        // SliderHorizontalThumbWidth = 18 epx -> radius 9 epx
        return std::max(DpiScaleByDpi(dpi, 9), 7);
    }
    return std::max(DpiScaleByDpi(dpi, 7), 5);
}

// focus halo drawn around the thumb, beyond its radius
int VirtSlider::HaloWidth() const {
    if (gGuiRoundedPopups) {
        return std::max(DpiScaleByDpi(GetHwnd() ? DpiGetForHwnd(GetHwnd()) : 96, 3), 2);
    }
    return std::max(ThumbRadius() / 2, 3);
}

Rect VirtSlider::TrackRectLocal() const {
    int r = ThumbRadius();
    int thick = std::max(r / 3, 3);
    if (gGuiRoundedPopups) {
        // SliderTrackThemeHeight = 4 epx
        HWND hwnd = GetHwnd();
        int dpi = hwnd ? DpiGetForHwnd(hwnd) : 96;
        thick = std::max(DpiScaleByDpi(dpi, 4), 2);
    }
    Rect c = {0, 0, bounds.dx, bounds.dy};
    int y = c.y + ((c.dy - thick) / 2);
    // inset so the focus halo fits at either end
    int pad = r + HaloWidth();
    int x = c.x + pad;
    int dx = std::max(c.dx - (2 * pad), 1);
    return {x, y, dx, thick};
}

Point VirtSlider::ThumbCenterLocal() const {
    Rect track = TrackRectLocal();
    int n = maxVal - minVal;
    float t = (n <= 0) ? 0 : (float)(value - minVal) / (float)n;
    HWND hwnd = GetHwnd();
    int off = (int)lroundf(t * (float)track.dx);
    int cx = (hwnd && HwndIsRtl(hwnd)) ? track.x + track.dx - off : track.x + off;
    return {cx, track.y + (track.dy / 2)};
}

Rect VirtSlider::ThumbHaloRectLocal() const {
    Point c = ThumbCenterLocal();
    int r = ThumbRadius() + HaloWidth();
    return {c.x - r, c.y - r, 2 * r, 2 * r};
}

int VirtSlider::ValueFromLocalX(int xLocal) {
    if (maxVal <= minVal) {
        return minVal;
    }
    Rect track = TrackRectLocal();
    int x = xLocal;
    HWND hwnd = GetHwnd();
    if (hwnd && HwndIsRtl(hwnd)) {
        x = track.x + track.dx - (xLocal - track.x);
    }
    float t = 0;
    if (track.dx > 0) {
        t = (float)(x - track.x) / (float)track.dx;
    }
    t = ClampF(t, 0, 1);
    int n = maxVal - minVal;
    return minVal + (int)lroundf(t * (float)n);
}

bool VirtSlider::IsAdjusting() const {
    return adjusting;
}

void VirtSlider::SetValue(int v, bool notify) {
    if (maxVal < minVal) {
        maxVal = minVal;
    }
    v = ClampI(v, minVal, maxVal);
    if (v == value) {
        if (!adjusting) {
            committed = v;
        }
        return;
    }
    value = v;
    if (!adjusting) {
        committed = v;
    }
    Invalidate();
    if (notify && onValueChanged.IsValid()) {
        onValueChanged.Call();
    }
}

Size VirtSlider::GetIdealSize() {
    HWND hwnd = GetHwnd();
    int dpi = hwnd ? DpiGetForHwnd(hwnd) : 96;
    int r = ThumbRadius() + HaloWidth();
    int dx = idealDx > 0 ? idealDx : DpiScaleByDpi(dpi, 88);
    return {dx, (2 * r) + DpiScaleByDpi(dpi, 4)};
}

void VirtSlider::Paint(VirtPaintCtx& ctx) {
    Rect track = TrackRectLocal();
    track.x += ctx.bounds.x;
    track.y += ctx.bounds.y;
    int r = ThumbRadius();
    HWND hwnd = GetHwnd();
    bool rtl = hwnd && HwndIsRtl(hwnd);
    Point c = ThumbCenterLocal();
    int cx = c.x + ctx.bounds.x;
    int cy = c.y + ctx.bounds.y;

    Color trackCol = GetColor(kColSliderTrack);
    bool pressed = adjusting || HasFlag(vwfPressed);
    bool hot = HasFlag(vwfHovered) || pressed;
    Color fillCol = GetColor(kColSliderFill);
    int radius = std::max(track.dy / 2, 1);
    if (gGuiRoundedPopups) {
        int dpi = hwnd ? DpiGetForHwnd(hwnd) : 96;
        bool enabled = HasFlag(vwfEnabled);
        Color surface = gColsWin[kColWinBg];
        bool lightBg = IsLightColor(surface);
        Color accent = fillCol;
        if (!enabled) {
            accent = lightBg ? BlendOver(kColBlack, surface, 0x37) : BlendOver(kColWhite, surface, 0x28);
        } else if (pressed) {
            accent = BlendOver(fillCol, surface, 0xcc);
        } else if (hot) {
            accent = BlendOver(fillCol, surface, 0xe6);
        }
        Color trk = !enabled ? BlendOver(lightBg ? kColBlack : kColWhite, surface, 0x18) : trackCol;
        ctx.gfx->FillRoundedRect(track, radius, trk);
        Rect fill = track;
        if (rtl) {
            fill.dx = track.x + track.dx - cx;
            fill.x = cx;
        } else {
            fill.dx = cx - track.x;
        }
        if (fill.dx > 0) {
            ctx.gfx->FillRoundedRect(fill, radius, accent);
        }
        Color outerFill = lightBg ? kColWhite : MkGray(0x45);
        Color outerBorder = lightBg ? BlendOver(kColBlack, surface, enabled ? 0x29 : 0x14)
                                    : BlendOver(MkRgb(255, 255, 255), surface, enabled ? 0x18 : 0x10);
        int d = r * 2;
        Rect outerRc = {cx - r, cy - r, d, d};
        ctx.gfx->FillEllipse(outerRc, outerBorder);
        Rect innerThumb = outerRc;
        innerThumb.Inflate(-1, -1);
        ctx.gfx->FillEllipse(innerThumb, outerFill);
        // inner accent dot: 12 epx rest, 14 epx hover, 10 epx pressed
        int dotEpx = !enabled ? 12 : (pressed ? 10 : (hot ? 14 : 12));
        int dotD = std::max(4, std::min(DpiScaleByDpi(dpi, dotEpx), d - 4));
        int dotR = dotD / 2;
        ctx.gfx->FillEllipse({cx - dotR, cy - dotR, dotR * 2, dotR * 2}, accent);
        if (enabled && HasFlag(vwfFocused) && (!root || !root->focusByMouse)) {
            GfxPaintWinUIFocusRing(ctx.gfx, ctx.bounds, DpiScaleByDpi(dpi, 4), lightBg, dpi);
        }
        return;
    }
    ctx.gfx->FillRoundedRect(track, radius, trackCol);
    Rect fill = track;
    if (rtl) {
        fill.dx = track.x + track.dx - cx;
        fill.x = cx;
    } else {
        fill.dx = cx - track.x;
    }
    if (fill.dx > 0) {
        ctx.gfx->FillRoundedRect(fill, radius, fillCol);
    }

    Color thumb = GetColor(hot ? kColSliderThumbHover : kColSliderThumb);
    int d = r * 2;
    if (HasFlag(vwfFocused)) {
        // focus: a halo around the thumb
        Rect halo = ThumbHaloRectLocal();
        halo.x += ctx.bounds.x;
        halo.y += ctx.bounds.y;
        ctx.gfx->FillEllipse(halo, fillCol, 80);
    }
    ctx.gfx->FillEllipse({cx - r, cy - r, d, d}, thumb);
}

void VirtSlider::ApplyFromEvent(const VirtMouseEvent& ev, bool commit) {
    Rect b = BoundsInWindow();
    int v = ValueFromLocalX(ev.ptWindow.x - b.x);
    SetValue(v, true);
    if (commit && onValueCommitted.IsValid()) {
        onValueCommitted.Call();
    }
}

void VirtSlider::OnMouseDown(VirtMouseEvent* ev) {
    if (ev->button != 0) {
        return;
    }
    adjusting = true;
    ApplyFromEvent(*ev, false);
    ev->didHandle = true;
}

void VirtSlider::OnMouseMove(VirtMouseEvent* ev) {
    if (!adjusting) {
        return;
    }
    ApplyFromEvent(*ev, false);
    ev->didHandle = true;
}

void VirtSlider::OnMouseUp(VirtMouseEvent* ev) {
    if (!adjusting || ev->button != 0) {
        return;
    }
    adjusting = false;
    ApplyFromEvent(*ev, false);
    committed = value;
    if (onValueCommitted.IsValid()) {
        onValueCommitted.Call();
    }
    ev->didHandle = true;
}

void VirtSlider::OnMouseWheel(VirtMouseEvent* ev) {
    if (ev->wheelDelta == 0) {
        return;
    }
    int prev = value;
    int dir = ev->wheelDelta > 0 ? 1 : -1;
    SetValue(value + dir, true);
    if (value != prev && onValueCommitted.IsValid()) {
        onValueCommitted.Call();
    }
    ev->didHandle = true;
}

// arrows step by 1 (Ctrl: by a tenth of the range), PgUp / PgDn by a tenth,
// Home / End go to the ends; left / right are mirrored in RTL
void VirtSlider::OnKeyDown(VirtKeyEvent* ev) {
    int bigStep = std::max((maxVal - minVal) / 10, 1);
    int step = ev->isCtrl ? bigStep : 1;
    HWND hwnd = GetHwnd();
    if (hwnd && HwndIsRtl(hwnd) && (ev->vkey == VK_LEFT || ev->vkey == VK_RIGHT)) {
        step = -step;
    }
    int v = value;
    switch (ev->vkey) {
        case VK_LEFT:
        case VK_DOWN:
            v -= step;
            break;
        case VK_RIGHT:
        case VK_UP:
            v += step;
            break;
        case VK_PRIOR:
            v += bigStep;
            break;
        case VK_NEXT:
            v -= bigStep;
            break;
        case VK_HOME:
            v = minVal;
            break;
        case VK_END:
            v = maxVal;
            break;
        default:
            return;
    }
    ev->didHandle = true;
    if (adjusting) {
        return;
    }
    int prev = value;
    SetValue(v, true);
    if (value != prev && onValueCommitted.IsValid()) {
        onValueCommitted.Call();
    }
}

void VirtSlider::OnMouseEnter() {
    Invalidate();
}

void VirtSlider::OnMouseLeave() {
    Invalidate();
}

void VirtSlider::OnCaptureLost() {
    adjusting = false;
    SetValue(committed, false);
}

//--- VirtSpacer

static Kind kindVirtCtrlSpacer = "virtCtrlSpacer";

VirtSpacer::VirtSpacer(int dx, int dy) {
    kind = kindVirtCtrlSpacer;
    idealSize = {dx, dy};
    flags |= vwfNoHitTest;
}

VirtSpacer::~VirtSpacer() = default;

Size VirtSpacer::GetIdealSize() {
    return idealSize;
}

//--- checked downcasts

// The kinds are the interned pointers defined above, so this is a pointer
// compare, not a string compare.
VirtText* AsVirtText(ILayout* l) {
    if (!l) {
        return nullptr;
    }
    Kind k = l->GetKind();
    // VirtLink and VirtButton are VirtText
    if (k == kindVirtCtrlText || k == kindVirtCtrlLink || k == kindVirtCtrlButton) {
        return (VirtText*)l;
    }
    return nullptr;
}

VirtButton* AsVirtButton(ILayout* l) {
    if (l && l->GetKind() == kindVirtCtrlButton) {
        return (VirtButton*)l;
    }
    return nullptr;
}

VirtIconButton* AsVirtIconButton(ILayout* l) {
    if (l && l->GetKind() == kindVirtCtrlIconButton) {
        return (VirtIconButton*)l;
    }
    return nullptr;
}

VirtCloseButton* AsVirtCloseButton(ILayout* l) {
    if (l && l->GetKind() == kindVirtCtrlCloseButton) {
        return (VirtCloseButton*)l;
    }
    return nullptr;
}

VirtLine* AsVirtLine(ILayout* l) {
    if (l && l->GetKind() == kindVirtCtrlLine) {
        return (VirtLine*)l;
    }
    return nullptr;
}

//--- hosting virtual controls in a window

void RefreshVirtTops(HWND hwnd, ILayout* layout, Rect bounds, VirtRoot** rootInOut) {
    if (!layout) {
        return;
    }
    Vec<VirtCtrl*> tops;
    CollectVirtCtrls(layout, tops);
    VirtRoot* root = *rootInOut;
    if (len(tops) == 0) {
        // nothing virtual in this window: nothing to paint or dispatch
        delete root;
        *rootInOut = nullptr;
        return;
    }
    if (!root) {
        root = new VirtRoot(hwnd);
        *rootInOut = root;
    }
    root->bounds = bounds;
    root->SetTops(tops);
    // A top-level control's `bounds` is relative to the root's origin, but
    // SetBounds() computed it against whatever origin the root had *then* -
    // for a first layout that's no root at all, and for a caller that lays out
    // before refreshing it's the previous origin. One incremental resize hides
    // it (the next pass agrees again), a single-shot one like maximizing does
    // not: everything paints an origin off and disappears. Re-apply the layout
    // rects now that the origin is current; descendants are relative to their
    // parent, which this fixes for them.
    for (VirtCtrl* w : tops) {
        if (!w->lastBounds.IsEmpty()) {
            w->SetBounds(w->lastBounds);
        }
    }
    root->needsLayout = false;
}

void LayoutTreeToSize(HWND hwnd, ILayout* layout, Size size, VirtRoot** rootInOut) {
    if (!layout) {
        return;
    }
    DpiScope dpiScope(hwnd);
    LayoutToSize(layout, size);
    RefreshVirtTops(hwnd, layout, Rect{0, 0, size.dx, size.dy}, rootInOut);
    // Virtual controls have no HWND. MoveWindow copies the host's bits, so a
    // size or child-visibility change leaves stale pixels until we invalidate.
    // CLIPCHILDREN keeps native children from being over-painted.
    if (hwnd && *rootInOut) {
        HwndInvalidate(hwnd, false);
    }
}

void PaintVirtTree(VirtRoot* root, HDC hdc, Rect clip, Color bg, Color transparentKey,
                   const Func1<Gfx*>& onAfterPaint) {
    if (!root || len(root->tops) == 0) {
        return;
    }
    HWND hwnd = root->hwnd;
    Rect rc = HwndClientRect(hwnd);
    if (!root->gfxBuf) {
        root->gfxBuf = new GfxDoubleBuffer();
    }
    Gfx* gfx = GfxCreateWithDoubleBuffer(hwnd, hdc, root->gfxBuf);
    gfx->transparentKey = transparentKey;
    gfx->FillRect(rc, bg);
    root->Paint(gfx, clip);
    if (onAfterPaint.IsValid()) {
        onAfterPaint.Call(gfx);
    }
    delete gfx;
}

bool VirtHostOnMessage(HWND hwnd, VirtRoot* root, UINT msg, WPARAM wp, LPARAM lp, LRESULT& res, Color bg) {
    if (!root || len(root->tops) == 0) {
        return false;
    }
    if (msg == WM_ERASEBKGND || msg == WM_PRINTCLIENT) {
        // A themed / darkmode checkbox asks the parent to paint under its
        // label (DrawThemeParentBackground). Claiming handled with no fill
        // left that label on a different color than the combos (issue #6017).
        // The DC is clipped to the child for that request, so this does not
        // blank the rest of the panel. WM_PAINT still double-buffers the
        // virtual controls.
        HDC hdc = (HDC)wp;
        if (hdc) {
            HdcFillRect(hdc, HwndClientRect(hwnd), bg);
        }
        res = msg == WM_ERASEBKGND ? TRUE : 0;
        return true;
    }
    if (msg == WM_NCHITTEST) {
        // a WC_STATIC answers HTTRANSPARENT, which sends the mouse to the
        // parent window instead - the virtual controls would never see a hover
        // or a click
        res = HTCLIENT;
        return true;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        PaintVirtTree(root, hdc, ToRect(ps.rcPaint), bg);
        EndPaint(hwnd, &ps);
        res = 0;
        return true;
    }
    return VirtTreeOnMessage(hwnd, root, msg, wp, lp, res);
}

// the tree lays out left-to-right; when the HWND has an RTL layout GDI mirrors
// the drawing for us but mouse coordinates arrive mirrored, so undo that before
// hit-testing
static LPARAM UnmirrorRtlLparam(HWND hwnd, LPARAM lp) {
    if (!HwndIsRtl(hwnd)) {
        return lp;
    }
    Point pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    UnmirrorRtl(hwnd, pt);
    return MAKELPARAM(pt.x, pt.y);
}

static bool IsVirtMouseMsg(UINT msg) {
    switch (msg) {
        case WM_MOUSEMOVE:
        case WM_MOUSELEAVE:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
        case WM_MOUSEWHEEL:
        case WM_GESTURENOTIFY:
        case WM_GESTURE:
        case WM_CONTEXTMENU:
            return true;
    }
    return false;
}

bool VirtTreeOnMessage(HWND hwnd, VirtRoot* root, UINT msg, WPARAM wp, LPARAM lp, LRESULT& res) {
    if (!root || len(root->tops) == 0) {
        return false;
    }
    // A tap parks the cursor where the finger was: no tooltip pops up there a
    // moment later, as it would for a mouse resting on a tab. The mouse
    // messages Windows makes of a tap don't reliably say they come from touch,
    // and those it makes under the still cursor after a relayout (the tab
    // switch) never do. So the finger's point is taken from its WM_POINTER*
    // messages, which come first, and no tooltip shows until the mouse moves
    // off it. A hovering pen still shows them.
    if (IsTouchPointerMessage(msg, wp)) {
        Point pt = HwndScreenToClient(hwnd, Point(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)));
        UnmirrorRtl(hwnd, pt);
        root->touchCursorPt = pt;
        root->hasTouchCursorPt = true;
        root->HideTooltip();
        return false;
    }
    if (msg == WM_SETCURSOR) {
        Point pt = HwndGetCursorPos(hwnd);
        UnmirrorRtl(hwnd, pt);
        if (IsMouseMessageFromFinger()) {
            root->touchCursorPt = pt;
            root->hasTouchCursorPt = true;
        } else if (root->hasTouchCursorPt && pt != root->touchCursorPt) {
            root->hasTouchCursorPt = false;
        }
        if (root->hasTouchCursorPt) {
            root->HideTooltip();
        } else {
            root->UpdateTooltip(pt);
        }
        Point ptLocal{0, 0};
        VirtCtrl* w = VirtAtPoint(root, pt, &ptLocal);
        // the cursor belongs to whichever ancestor claims it first
        while (w) {
            Rect b = w->BoundsInWindow();
            if (w->OnSetCursor({pt.x - b.x, pt.y - b.y})) {
                res = TRUE;
                return true;
            }
            w = w->parent;
        }
        return false;
    }
    if (IsVirtMouseMsg(msg)) {
        // WM_CONTEXTMENU and the wheel come in screen coordinates, which
        // VirtRoot::OnMessage converts itself
        bool inClientCoords =
            (msg != WM_CONTEXTMENU) && (msg != WM_MOUSEWHEEL) && (msg != WM_GESTURE) && (msg != WM_GESTURENOTIFY);
        LPARAM lp2 = inClientCoords ? UnmirrorRtlLparam(hwnd, lp) : lp;
        return root->OnMessage(msg, wp, lp2, res);
    }
    if (msg == WM_KEYDOWN || msg == WM_CHAR || msg == WM_CAPTURECHANGED) {
        return root->OnMessage(msg, wp, lp, res);
    }
    return false;
}

//--- VirtRichText

// A small markup with links, keyboard shortcuts and bold runs, parsed into a
// VirtRichText: a virtual control that wraps, paints and hit-tests itself.
void (*gTipOpenUrl)(Str url) = nullptr;
TempStr (*gTipCommandShortcutTemp)(Str cmdName) = nullptr;
TempStr (*gTipLinkTooltipTemp)(Str target) = nullptr;
void (*gTipRunCommand)(HWND hwnd, Str cmd) = nullptr;

static Kind kindVirtRichText = "virtRichText";

VirtRichText::VirtRichText() {
    onMouseDown = MkMethod1<VirtRichText, VirtMouseEvent*, &VirtRichText::OnMouseDown>(this);
    onMouseUp = MkMethod1<VirtRichText, VirtMouseEvent*, &VirtRichText::OnMouseUp>(this);
    onSetCursor = MkMethod1<VirtRichText, VirtSetCursorEvent*, &VirtRichText::OnSetCursor>(this);
    onGetTooltip = MkMethod1<VirtRichText, VirtTooltipEvent*, &VirtRichText::OnGetTooltip>(this);

    kind = kindVirtRichText;
    colorDefaults = gColsRichText;
    nColors = kColRichCount;
}

VirtRichText::~VirtRichText() {
    Reset();
}

void VirtRichText::Reset() {
    TipWord* w = words.next;
    while (w) {
        TipWord* next = w->next;
        str::Free(w->text);
        delete w;
        w = next;
    }
    TipLink* l = links.next;
    while (l) {
        TipLink* next = l->next;
        str::Free(l->cmd);
        delete l;
        l = next;
    }
    words.next = nullptr;
    links.next = nullptr;
    lastWord = nullptr;
    lastLink = nullptr;
    totalDx = 0;
    totalDy = 0;
    layoutDx = -1;
}

int TipWordCount(VirtRichText* tip) {
    int n = 0;
    for (TipWord* w = tip->words.next; w; w = w->next) {
        n++;
    }
    return n;
}

int TipLinkCount(VirtRichText* tip) {
    int n = 0;
    for (TipLink* l = tip->links.next; l; l = l->next) {
        n++;
    }
    return n;
}

// appends at the end, so words and links stay in source order
static TipWord* AppendTipWord(VirtRichText& tip, Str text) {
    auto* w = new TipWord();
    str::ReplaceWithCopy(&w->text, text);
    if (tip.lastWord) {
        tip.lastWord->next = w;
    } else {
        tip.words.next = w;
    }
    tip.lastWord = w;
    tip.wordsMeasured = false;
    return w;
}

static TipLink* AppendTipLink(VirtRichText& tip, Str cmd) {
    auto* l = new TipLink();
    str::ReplaceWithCopy(&l->cmd, cmd);
    if (tip.lastLink) {
        tip.lastLink->next = l;
    } else {
        tip.links.next = l;
    }
    tip.lastLink = l;
    return l;
}

// drops the link appended last; the parser adds it before it knows whether the
// link text produced any words
static void RemoveLastTipLink(VirtRichText& tip) {
    TipLink* link = tip.lastLink;
    if (!link) {
        return;
    }
    TipLink* prev = nullptr;
    for (TipLink* l = tip.links.next; l && l != link; l = l->next) {
        prev = l;
    }
    if (prev) {
        prev->next = nullptr;
    } else {
        tip.links.next = nullptr;
    }
    tip.lastLink = prev;
    str::Free(link->cmd);
    delete link;
}

static bool IsTipWhitespace(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static void AdvanceTipText(Str& s, int n = 1) {
    ReportIf(n < 0 || n > s.len);
    if (n >= s.len) {
        s = {};
        return;
    }
    s.s += n;
    s.len -= n;
}

static void SkipTipWhitespace(Str& s) {
    while (len(s) > 0 && IsTipWhitespace(s.s[0])) {
        AdvanceTipText(s);
    }
}

// closing ']' for the '[' at (textStart - 1); supports nested brackets in link text
static Str FindMarkdownLinkTextEnd(Str textStart) {
    int depth = 1;
    for (int i = 0; i < textStart.len; i++) {
        char c = textStart.s[i];
        if (c == '[') {
            depth++;
        } else if (c == ']') {
            depth--;
            if (depth == 0) {
                return Str(textStart.s + i, textStart.len - i);
            }
        }
    }
    return {};
}

// closing ')' for the '(' before cmdStart; balances parens in http(s) targets
static Str FindMarkdownLinkCmdEnd(Str cmdStart) {
    if (str::StartsWith(cmdStart, StrL("http://")) || str::StartsWith(cmdStart, StrL("https://"))) {
        int depth = 0;
        for (int i = 0; i < cmdStart.len; i++) {
            char c = cmdStart.s[i];
            if (c == '(') {
                depth++;
            } else if (c == ')') {
                if (depth > 0) {
                    depth--;
                } else {
                    return Str(cmdStart.s + i, cmdStart.len - i);
                }
            }
        }
        return {};
    }
    return str::SliceFromChar(cmdStart, ')');
}

static void AppendTipWordsFromText(VirtRichText& tip, Str text, bool isLink, TipLink* link, bool isBold = false) {
    int i = 0;
    while (i < text.len) {
        while (i < text.len && IsTipWhitespace(text.s[i])) {
            i++;
        }
        if (i >= text.len) {
            break;
        }
        int wordStart = i;
        while (i < text.len && !IsTipWhitespace(text.s[i])) {
            i++;
        }
        TipWord* w = AppendTipWord(tip, Str(text.s + wordStart, i - wordStart));
        w->isLink = isLink;
        w->isBold = isBold;
        w->link = link;
    }
}

// the first word emitted after `prev` (the list tail before the token was
// parsed), or null when the token emitted nothing
static TipWord* FirstWordAfter(VirtRichText& tip, TipWord* prev) {
    return prev ? prev->next : tip.words.next;
}

// mark the first word emitted for a token as having no space before it, so the
// layout draws it flush against the preceding word (e.g. "**foo**:" -> "foo:")
static void SetNoSpaceBefore(VirtRichText& tip, TipWord* prev, bool noSpace) {
    TipWord* first = FirstWordAfter(tip, prev);
    if (noSpace && first) {
        first->noSpaceBefore = true;
    }
}

// index of the ')' that matches s[0]=='(', or -1
static int MatchingCloseParen(Str s) {
    if (len(s) == 0 || s.s[0] != '(') {
        return -1;
    }
    int depth = 0;
    for (int i = 0; i < s.len; i++) {
        char c = s.s[i];
        if (c == '(') {
            depth++;
        } else if (c == ')') {
            depth--;
            if (depth == 0) {
                return i;
            }
        }
    }
    return -1;
}

// true if s starts with "(prefix/" (prefix e.g. "Key" or "Kbd")
static bool StartsWithParenPrefix(Str s, Str prefix) {
    // "(" + prefix + "/"
    if (len(s) < 2 + len(prefix) + 1) {
        return false;
    }
    if (s.s[0] != '(') {
        return false;
    }
    if (!str::StartsWith(Str(s.s + 1, s.len - 1), prefix)) {
        return false;
    }
    return s.s[1 + len(prefix)] == '/';
}

// emit (Kbd/...) content as one or more key-cap words (", "-separated, like
// the keyboard help sheet when a command has multiple bindings)
static void AppendKbdWords(VirtRichText& tip, Str content, bool noSpace) {
    // trim leading/trailing whitespace on the whole content
    while (len(content) > 0 && IsTipWhitespace(content.s[0])) {
        content.s++;
        content.len--;
    }
    while (len(content) > 0 && IsTipWhitespace(content.s[content.len - 1])) {
        content.len--;
    }
    if (len(content) == 0) {
        return;
    }
    StrVec toks;
    Split(&toks, content, StrL(", "));
    int n = len(toks);
    bool any = false;
    for (int i = 0; i < n; i++) {
        Str t = toks.At(i);
        while (len(t) > 0 && IsTipWhitespace(t.s[0])) {
            t.s++;
            t.len--;
        }
        while (len(t) > 0 && IsTipWhitespace(t.s[t.len - 1])) {
            t.len--;
        }
        if (len(t) == 0) {
            continue;
        }
        TipWord* w = AppendTipWord(tip, t);
        w->isKbd = true;
        if (!any) {
            w->noSpaceBefore = noSpace;
            any = true;
        }
    }
    if (!any) {
        TipWord* w = AppendTipWord(tip, content);
        w->isKbd = true;
        w->noSpaceBefore = noSpace;
    }
}

// Text from outside the app -- a clipboard string, a file name -- can contain
// anything the markup uses, so this adds it as plain words with nothing
// interpreted.
// adds text with no markup interpreted, for strings from outside the app
void VirtRichText::AddPlainText(Str text) {
    AppendTipWordsFromText(*this, text, false, nullptr);
    layoutDx = -1;
}

// With no shortcut callback, (Key/...) stays literal.
static TempStr CommandShortcutTemp(Str cmdName) {
    if (!gTipCommandShortcutTemp) {
        return {};
    }
    return gTipCommandShortcutTemp(cmdName);
}

void InitKeyHint(VirtRichText* t, PlatformFont* font, Str key, Str desc, Color colTxt, Color colBg) {
    ParseTipInto(t, str::JoinTemp(StrL("(Kbd/"), key, StrL(") "), desc));
    t->font = font;
    // a hint is not a link, so it takes the plain text color
    t->SetColor(kColRichText, colTxt);
    t->SetColor(kColRichLink, colTxt);
    t->SetColor(kColRichBg, colBg);
    int padX = DpiScale(8);
    t->padding = Insets{0, padX, 0, padX};
}

VirtRichText* NewKeyHint(PlatformFont* font, Str key, Str desc, Color colTxt, Color colBg) {
    auto* t = new VirtRichText();
    InitKeyHint(t, font, key, desc, colTxt, colBg);
    return t;
}

void ParseTipInto(VirtRichText* tipIn, Str s) {
    VirtRichText& tip = *tipIn;
    if (len(s) == 0) {
        return;
    }
    str::Builder expanded;
    Str sp = s;
    // first pass: expand (Key/CmdXxx) to shortcut strings (only for real commands).
    // Uses balanced parens so nesting works: (Kbd/(Key/CmdFoo)) → (Kbd/Ctrl + …)
    while (len(sp) > 0) {
        if (StartsWithParenPrefix(sp, StrL("Key"))) {
            int end = MatchingCloseParen(sp);
            if (end > 5) {
                Str cmdName(sp.s + 5, end - 5); // skip "(Key/"
                TempStr shortcut = CommandShortcutTemp(cmdName);
                if (shortcut.s) {
                    expanded.Append(shortcut);
                    AdvanceTipText(sp, end + 1);
                    continue;
                }
            }
        }
        expanded.AppendChar(sp.s[0]);
        AdvanceTipText(sp);
    }

    // second pass: split into words, detecting [text](link), (Kbd/...), **bold**
    Str p = ToStr(expanded);
    while (len(p) > 0) {
        const char* beforeWs = p.s;
        SkipTipWhitespace(p);
        if (len(p) == 0) {
            break;
        }
        // this token abuts the previous with no whitespace between them (e.g. the
        // ':' right after "**foo**"), so it draws with no space before it
        TipWord* prevWord = tip.lastWord;
        bool noSpace = (p.s == beforeWs) && (prevWord != nullptr);

        // (Kbd/shortcut text) — key-cap(s); content already has (Key/...) expanded
        if (StartsWithParenPrefix(p, StrL("Kbd"))) {
            int end = MatchingCloseParen(p);
            if (end > 5) {
                Str content(p.s + 5, end - 5); // skip "(Kbd/"
                AppendKbdWords(tip, content, noSpace);
                AdvanceTipText(p, end + 1);
                continue;
            }
        }

        // **bold text**
        if (p.len >= 4 && p.s[0] == '*' && p.s[1] == '*') {
            Str after(p.s + 2, p.len - 2);
            int end = str::IndexOf(after, StrL("**"));
            if (end >= 0) {
                Str boldText(after.s, end);
                AppendTipWordsFromText(tip, boldText, false, nullptr, true);
                SetNoSpaceBefore(tip, prevWord, noSpace);
                AdvanceTipText(p, 2 + end + 2);
                continue;
            }
        }

        // a standalone '*' (not the '**' that starts bold) is a bullet used to
        // separate items visually; render it as a middle dot
        if (p.s[0] == '*' && (p.len == 1 || IsTipWhitespace(p.s[1]))) {
            TipWord* w = AppendTipWord(tip, StrL("\xc2\xb7")); // U+00B7 MIDDLE DOT
            w->noSpaceBefore = noSpace;
            AdvanceTipText(p, 1);
            continue;
        }

        if (p.s[0] == '[') {
            Str textStart(p.s + 1, p.len - 1);
            Str textEnd = FindMarkdownLinkTextEnd(textStart);
            if (textEnd && textEnd.len > 1 && textEnd.s[1] == '(') {
                Str cmdStart(textEnd.s + 2, textEnd.len - 2);
                Str cmdEnd = FindMarkdownLinkCmdEnd(cmdStart);
                if (cmdEnd) {
                    if (textEnd.s > textStart.s) {
                        Str linkCmd(cmdStart.s, (int)(cmdEnd.s - cmdStart.s));
                        Str linkText(textStart.s, (int)(textEnd.s - textStart.s));

                        TipLink* link = AppendTipLink(tip, ResolveLinkCmdTemp(linkCmd));
                        AppendTipWordsFromText(tip, linkText, true, link);
                        link->firstWord = FirstWordAfter(tip, prevWord);
                        link->lastWord = tip.lastWord;

                        if (link->firstWord) {
                            SetNoSpaceBefore(tip, prevWord, noSpace);
                            AdvanceTipText(p, (int)(cmdEnd.s - p.s) + 1);
                            continue;
                        }
                        // the link text was empty, so it produced no words
                        RemoveLastTipLink(tip);
                    } else {
                        // empty [text]: treat the whole markup as literal text
                        TipWord* w = AppendTipWord(tip, Str(p.s, (int)(cmdEnd.s - p.s) + 1));
                        w->noSpaceBefore = noSpace;
                        AdvanceTipText(p, (int)(cmdEnd.s - p.s) + 1);
                        continue;
                    }
                }
            }
            // not a valid [text](link) — fall through (e.g. "[CIW]" in a filename)
        }

        // regular word; stop at '[', '**', or '(Kbd/' so those stay separate tokens.
        // Only break when i > 0 so malformed markup at offset 0 still consumes a char
        // instead of looping forever.
        int wordStart = 0;
        int i = 0;
        while (i < p.len && !IsTipWhitespace(p.s[i])) {
            if (i > 0) {
                if (p.s[i] == '*' && i + 1 < p.len && p.s[i + 1] == '*') {
                    break; // start of **bold**
                }
                if (p.s[i] == '(' && StartsWithParenPrefix(Str(p.s + i, p.len - i), StrL("Kbd"))) {
                    break;
                }
                if (p.s[i] == '[') {
                    Str textStart(p.s + i + 1, p.len - i - 1);
                    Str textEnd = FindMarkdownLinkTextEnd(textStart);
                    if (textEnd && textEnd.len > 1 && textEnd.s[1] == '(' &&
                        FindMarkdownLinkCmdEnd(Str(textEnd.s + 2, textEnd.len - 2))) {
                        break;
                    }
                }
            }
            i++;
        }
        if (i > wordStart) {
            TipWord* w = AppendTipWord(tip, Str(p.s + wordStart, i - wordStart));
            w->noSpaceBefore = noSpace;
        }
        if (i < p.len) {
            AdvanceTipText(p, i);
        } else {
            break;
        }
    }
}

// measures every word and wraps them into areaWidth. Positions are relative to
// the control's content origin, so they survive the control being moved
void VirtRichText::LayoutText(int areaWidth) {
    int dpi = DpiGet();
    bool needMeasure = !wordsMeasured || measuredFont != font || measuredDpi != dpi;
    if (areaWidth == layoutDx && !needMeasure) {
        return;
    }
    layoutDx = areaWidth;
    if (needMeasure) {
        PlatformFont* boldFont = nullptr;
        int kbdPadX = DpiScale(7);
        // a pixel above/below so descenders and the key-cap border stay inside the
        // box; both kinds of word get it so they share a baseline when VCentered
        int padY = DpiScale(1);
        for (TipWord* w = words.next; w; w = w->next) {
            if (w->isBold && !boldFont) {
                boldFont = GetBoldPlatformFont(font);
            }
            PlatformFont* use = (w->isBold && boldFont) ? boldFont : font;
            Size sz = GfxMeasureText(use, w->text);
            w->dx = sz.dx + (w->isKbd ? (2 * kbdPadX) : 0);
            w->dy = sz.dy + (2 * padY);
        }
        // the font's own space advance: a fixed value doesn't scale with dpi
        measuredSpaceWidth = GfxMeasureText(font, StrL(" ")).dx;
        if (measuredSpaceWidth <= 0) {
            measuredSpaceWidth = DpiScale(4);
        }
        measuredFont = font;
        measuredDpi = dpi;
        wordsMeasured = true;
    }

    int startX = 0;
    int startY = 0;
    int x = startX;
    int y = startY;
    int lineHeight = 0;
    int spaceWidth = measuredSpaceWidth;
    int maxX = startX;
    for (TipWord* w = words.next; w; w = w->next) {
        // space goes before the word, so words abutting the previous token
        // (noSpaceBefore, e.g. the ':' in "**foo**:") draw flush against it
        int space = (x > startX && !w->noSpaceBefore) ? spaceWidth : 0;
        if (x > startX && x + space + w->dx > startX + areaWidth) {
            // wrap to next line
            x = startX;
            y += lineHeight + 2;
            lineHeight = 0;
            space = 0;
        }
        x += space;
        w->x = x;
        w->y = y;
        x += w->dx;
        maxX = std::max(x, maxX);
        lineHeight = std::max(w->dy, lineHeight);
    }

    // shorter words (plain vs key-cap) sit on the same visual center / baseline
    for (TipWord* w = words.next; w;) {
        int lineY = w->y;
        int lineH = 0;
        TipWord* lineEnd = w;
        for (TipWord* t = w; t && t->y == lineY; t = t->next) {
            lineH = std::max(lineH, t->dy);
            lineEnd = t;
        }
        TipWord* nextLine = lineEnd->next;
        for (TipWord* t = w; t != nextLine; t = t->next) {
            t->y = lineY + ((lineH - t->dy) / 2);
        }
        w = nextLine;
    }

    totalDx = maxX - startX;
    totalDy = (y - startY) + lineHeight;
}

// the sizes below include padding: SetBounds() lays the words out in the
// content rect, so a box that didn't count it would hand us too little room
// and the text would wrap or get cut off
int VirtRichText::MinIntrinsicWidth(int) {
    LayoutText(1 << 20);
    return totalDx + padding.left + padding.right;
}

int VirtRichText::MinIntrinsicHeight(int width) {
    int padX = padding.left + padding.right;
    int dx = (width > padX) ? (width - padX) : (1 << 20);
    LayoutText(dx);
    return totalDy + padding.top + padding.bottom;
}

Size VirtRichText::GetIdealSize() {
    LayoutText(layoutDx > 0 ? layoutDx : (1 << 20));
    return {totalDx + padding.left + padding.right, totalDy + padding.top + padding.bottom};
}

Size VirtRichText::Layout(Constraints bc) {
    int padX = padding.left + padding.right;
    int dx = (bc.max.dx == Inf) ? (1 << 20) : std::max(bc.max.dx - padX, 1);
    LayoutText(dx);
    return bc.Constrain({totalDx + padX, totalDy + padding.top + padding.bottom});
}

void VirtRichText::SetBounds(Rect r) {
    VirtCtrl::SetBounds(r);
    Rect content = r;
    content.SubTB(padding.top, padding.bottom);
    content.SubLR(padding.left, padding.right);
    LayoutText(content.dx);
}

// size queries (e.g. WM_GETMINMAXINFO's) re-wrap the words to the width they
// ask about; wrap them back to our bounds before drawing or hit-testing
void VirtRichText::WrapToBounds() {
    int dx = lastBounds.dx - padding.left - padding.right;
    if (dx > 0) {
        LayoutText(dx);
    }
}

// how far above a word's bottom its link underline is: low enough to clear descenders
constexpr int kTipLinkUnderlineInset = 1;

// one underline per line the link's words wrapped onto, in word coordinates
void TipLinkUnderlines(TipLink* link, Vec<Rect>& out) {
    TipWord* last = link->lastWord;
    TipWord* lineStart = link->firstWord;
    if (!lineStart || !last) {
        return;
    }
    for (TipWord* w = lineStart; w; w = w->next) {
        // a wrapped word starts back at the left (y differs within a line: VCenter)
        bool lineEnds = w == last || !w->next || w->next->x <= w->x;
        if (!lineEnds) {
            continue;
        }
        int y = lineStart->y + lineStart->dy - kTipLinkUnderlineInset;
        VecAppend(out, Rect(lineStart->x, y, w->x + w->dx - lineStart->x, 0));
        if (w == last) {
            break;
        }
        lineStart = w->next;
    }
}

// draws the words (link words in kColRichLink, underlined; others in kColRichText;
// isKbd words as key-caps like the keyboard help sheet)
void VirtRichText::Paint(VirtPaintCtx& ctx) {
    WrapToBounds();
    Gfx* gfx = ctx.gfx;
    PlatformFont* boldFont = nullptr;
    Color textCol = GetColor(kColRichText);
    Color linkCol = GetColor(kColRichLink);
    if (linkCol == kColorUnset) {
        linkCol = textCol;
    }
    Color bgCol = GetColor(kColRichBg);
    // key-cap colors: AccentColor on the background the text sits on
    if (bgCol == kColorUnset) {
        bgCol = IsLightColor(textCol) ? MkGray(0x22) : MkGray(0xf2);
    }
    Color capBg = AccentColor(bgCol, 16);
    Color capBorder = AccentColor(bgCol, 40);
    int dpi = GetHwnd() ? DpiGetForHwnd(GetHwnd()) : DpiGet();
    int rad = DpiScaleByDpi(dpi, gGfxRoundedRectTakesRadius ? 4 : 5);
    // words are laid out at (0, 0); shift them to where we are
    int offX = ctx.content.x;
    int offY = ctx.content.y;

    // same VCenter box for key-caps and body so they share a baseline
    u32 wordFmt = gfxTextVCenter | gfxTextNoClip | gfxTextSingleLine;
    for (TipWord* w = words.next; w; w = w->next) {
        Rect rc{offX + w->x, offY + w->y, w->dx, w->dy};
        if (w->isKbd) {
            gfx->FillRoundedRect(rc, rad, capBg, capBorder);
            gfx->DrawText(w->text, rc, wordFmt | gfxTextCenter, font, textCol);
            continue;
        }
        if (w->isBold && !boldFont) {
            boldFont = GetBoldPlatformFont(font);
        }
        PlatformFont* use = (w->isBold && boldFont) ? boldFont : font;
        gfx->DrawText(w->text, rc, wordFmt | gfxTextLeft, use, w->isLink ? linkCol : textCol);
    }
    // underline each link
    Vec<Rect> lines;
    for (TipLink* link = links.next; link; link = link->next) {
        VecReset(lines);
        TipLinkUnderlines(link, lines);
        for (Rect r : lines) {
            r.Offset(offX, offY);
            gfx->DrawLine(r, linkCol);
        }
    }
}

// the link under a point in our own coordinates, or null
TipLink* VirtRichText::LinkAt(Point ptLocal) {
    WrapToBounds();
    int x = ptLocal.x - padding.left;
    int y = ptLocal.y - padding.top;
    for (TipWord* w = words.next; w; w = w->next) {
        if (!w->isLink) {
            continue;
        }
        Rect wr = {w->x, w->y, w->dx, w->dy};
        if (wr.Contains(Point(x, y))) {
            return w->link;
        }
    }
    return nullptr;
}

// a click on a link runs it; anything else bubbles up to whoever hosts us
// LayoutText's line pitch: a word's height with a pixel above and below it,
// and 2 between the lines
int VirtFixedLinesText::FixedDy() {
    int lineDy = PlatformFontMeasureText(font, StrL("Ag")).dy + (2 * DpiScale(1));
    return (lineDy * nLines) + (2 * (nLines - 1)) + padding.top + padding.bottom;
}

// wraps to the width it is given. The unwrapped line is not a minimum, or a
// long note becomes the window's minimum width instead of wrapping inside it.
int VirtFixedLinesText::MinIntrinsicWidth(int) {
    return 0;
}

// the height is ours in all three, or the box would follow the text: it is
// laid out (and sized) while empty, and every text is a different length
Size VirtFixedLinesText::GetIdealSize() {
    Size sz = VirtRichText::GetIdealSize();
    sz.dy = FixedDy();
    return sz;
}

int VirtFixedLinesText::MinIntrinsicHeight(int width) {
    VirtRichText::MinIntrinsicHeight(width); // wraps to `width`
    return FixedDy();
}

Size VirtFixedLinesText::Layout(Constraints bc) {
    Size sz = VirtRichText::Layout(bc);
    sz.dy = FixedDy();
    return bc.Constrain(sz);
}

// a longer text is cut off rather than spilling over what sits below
void VirtFixedLinesText::Paint(VirtPaintCtx& ctx) {
    Rect clip = ctx.bounds.Intersect(ctx.clip);
    if (clip.IsEmpty()) {
        return;
    }
    ctx.gfx->PushClip(clip);
    Color bg = GetColor(kColRichBg);
    if (gGuiRoundedPopups && !ColorSkipsPaint(borderCol)) {
        HWND hwnd = GetHwnd();
        int dpi = hwnd ? DpiGetForHwnd(hwnd) : DpiGet();
        int rad = DpiScaleByDpi(dpi, 4);
        Color cardFill = ColorSkipsPaint(bg) ? kColorTransparent : bg;
        Color stroke = ColorSkipsPaint(bg) ? borderCol : VirtCardStrokeColor(bg);
        ctx.gfx->FillRoundedRect(ctx.bounds, rad, cardFill, stroke);
        VirtRichText::Paint(ctx);
        ctx.gfx->PopClip();
        return;
    }
    if (!ColorSkipsPaint(bg)) {
        ctx.gfx->FillRect(ctx.bounds, bg);
    }
    VirtRichText::Paint(ctx);
    if (!ColorSkipsPaint(borderCol)) {
        ctx.gfx->DrawRect(ctx.bounds, borderCol);
    }
    ctx.gfx->PopClip();
}

// Reset() drops the word layout, so re-wrap to the width we already have
void VirtFixedLinesText::SetText(Str s) {
    Reset();
    AddPlainText(s);
    LayoutText(ContentRectInWindow().dx);
    Invalidate();
}

void VirtRichText::OnMouseDown(VirtMouseEvent* ev) {
    if (ev->button != 0) {
        return;
    }
    if (LinkAt(ev->pt) || onClick.IsValid()) {
        ev->didHandle = true;
    }
}

void VirtRichText::OnMouseUp(VirtMouseEvent* ev) {
    if (ev->button != 0) {
        return;
    }
    TipLink* link = LinkAt(ev->pt);
    if (!link) {
        if (onClick.IsValid()) {
            onClick.Call(ev);
            ev->didHandle = true;
        }
        return;
    }
    HWND hwnd = hwndForCmds ? hwndForCmds : GetHwnd();
    ExecuteTipLink(hwnd, link->cmd);
    ev->didHandle = true;
}

void VirtRichText::OnSetCursor(VirtSetCursorEvent* ev) {
    if (!LinkAt(ev->ptLocal) && !onClick.IsValid()) {
        return;
    }
    SetCursorCached(IDC_HAND);
    ev->didHandle = true;
}

void VirtRichText::OnGetTooltip(VirtTooltipEvent* ev) {
    TipLink* link = LinkAt(ev->ptLocal);
    if (!link) {
        return;
    }
    ev->tip = gTipLinkTooltipTemp ? gTipLinkTooltipTemp(link->cmd) : str::DupTemp(link->cmd);
}

// runs a link target: "Cmd..." sends the command to hwnd, a url goes to gTipOpenUrl.
// Cmd targets may include arguments (e.g. "CmdFixDefaultApp .pdf"); those go through
// CreateCommandFromDefinition so FrameOnCommand sees a CustomCommand with args.
void ExecuteTipLink(HWND hwnd, Str cmd) {
    if (len(cmd) == 0) {
        return;
    }
    if (str::StartsWith(cmd, StrL("Cmd"))) {
        if (gTipRunCommand) {
            gTipRunCommand(hwnd, cmd);
        }
        return;
    }
    if (str::StartsWith(cmd, StrL("http://")) || str::StartsWith(cmd, StrL("https://"))) {
        if (gTipOpenUrl) {
            gTipOpenUrl(cmd);
        }
    }
}

bool VirtRichText::HasRichContent() {
    if (links.next) {
        return true;
    }
    for (TipWord* w = words.next; w; w = w->next) {
        if (w->isBold || w->isKbd) {
            return true;
        }
    }
    return false;
}

// reconstructs the plain (link markup removed, Key/ expanded) text
TempStr VirtRichText::PlainTextTemp() {
    str::Builder sb;
    for (TipWord* w = words.next; w; w = w->next) {
        if (w != words.next && !w->noSpaceBefore) {
            sb.AppendChar(' ');
        }
        sb.Append(w->text);
    }
    return ToStrTemp(sb);
}

VirtRichText* ParseTip(Str s) {
    auto* tip = new VirtRichText();
    ParseTipInto(tip, s);
    return tip;
}

// the equivalent of the [text](cmd) markup for a `text` that comes from outside
// the app: it becomes a link to `cmd` with nothing in it interpreted
void VirtRichText::AddPlainLink(Str text, Str cmd) {
    TipWord* prevWord = lastWord;
    TipLink* link = AppendTipLink(*this, ResolveLinkCmdTemp(cmd));
    AppendTipWordsFromText(*this, text, true, link);
    link->firstWord = FirstWordAfter(*this, prevWord);
    link->lastWord = lastWord;
    if (!link->firstWord) {
        // `text` was empty so it produced no words
        RemoveLastTipLink(*this);
    }
    layoutDx = -1;
}
