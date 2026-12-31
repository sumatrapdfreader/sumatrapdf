/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "gui/Dpi.h"

#include "base/Win.h"

#include "gui/Layout.h"

static bool gEnableDebugLayout = false;

void dbglayout(Str s) {
    if (!gEnableDebugLayout) {
        return;
    }
    log(s);
}

static void LogAppendNum(str::Builder& s, int n, Str suffix) {
    if (n == Inf) {
        s.Append(StrL("Inf"));
    } else {
        s.Append(fmt("%d", n));
    }
    if (suffix) {
        s.Append(suffix);
    }
}

void LogConstraints(Constraints c, Str suffix) {
    if (!gEnableDebugLayout) {
        return;
    }
    // Debug-only; "dx: Inf - Inf dy: Inf - Inf <suffix>" is tiny.
    char sScratch[128]{};
    str::Builder s;
    s.UseExternalBuffer(Str(sScratch, sizeofi(sScratch)));
    if (c.min.dx == c.max.dx) {
        s.Append(StrL("dx: "));
        LogAppendNum(s, c.min.dx, StrL(" "));
    } else {
        s.Append(StrL("dx: "));
        LogAppendNum(s, c.min.dx, StrL(" - "));
        LogAppendNum(s, c.max.dx, StrL(" "));
    }
    if (c.min.dy == c.max.dy) {
        s.Append(StrL("dy: "));
        LogAppendNum(s, c.min.dy, StrL(" "));
    } else {
        s.Append(StrL("dy: "));
        LogAppendNum(s, c.min.dy, StrL(" - "));
        LogAppendNum(s, c.max.dy, StrL(" "));
    }
    s.Append(suffix);
    dbglayout(ToStr(s));
}

bool IsCollapsed(ILayout* l) {
    return l->GetVisibility() == Visibility::Collapse;
}

// sets the reading direction of a whole tree; takes effect on the next layout
void LayoutSetRtl(ILayout* root, bool rtl) {
    if (!root) {
        return;
    }
    root->SetRtl(rtl);
    int n = root->LayoutChildCount();
    for (int i = 0; i < n; i++) {
        LayoutSetRtl(root->LayoutChildAt(i), rtl);
    }
}

// A layout tree is a tree, not a graph: adding a child that (directly or
// through wrappers) is the parent again makes every measuring pass recurse
// until the stack is gone - e.g. box->AddChild(new Padding(box, ...)) instead
// of wrapping the child that needs the padding
// returned when a child is refused, so callers can still tweak "the element"
static boxElementInfo gRefusedBoxElement;

static bool LayoutTreeContains(ILayout* l, ILayout* needle) {
    if (!l) {
        return false;
    }
    if (l == needle) {
        return true;
    }
    int n = l->LayoutChildCount();
    for (int i = 0; i < n; i++) {
        if (LayoutTreeContains(l->LayoutChildAt(i), needle)) {
            return true;
        }
    }
    return false;
}

void PositionRB(const Rect& container, Rect& r) {
    r.x = container.dx - r.dx;
    r.y = container.dy - r.dy;
}

void MoveXY(Rect& r, int x, int y) {
    r.x += x;
    r.y += y;
}

int Scale(int v, i64 num, i64 den) {
    if (den == 0) {
        return 0;
    }
    i64 res = (i64(v) * num) / den;
    return int(res);
}

int GuardInf(int a, int b) {
    if (a == Inf) {
        return Inf;
    }
    return b;
}

Constraints ExpandInf() {
    Size min{0, 0};
    Size max{Inf, Inf};
    return Constraints{min, max};
}

Constraints ExpandHeight(int width) {
    Size min{width, 0};
    Size max{width, Inf};
    return Constraints{min, max};
}

Constraints Loose(const Size size) {
    return Constraints{Size{}, size};
}

Constraints Tight(const Size size) {
    return Constraints{size, size};
}

Size Constraints::Constrain(Size size) const {
    int w = ClampI(size.dx, min.dx, max.dx);
    int h = ClampI(size.dy, min.dy, max.dy);
    return Size{w, h};
}

bool Constraints::HasBoundedHeight() const {
    return max.dy < Inf;
}

bool Constraints::HasBoundedWidth() const {
    return max.dx < Inf;
}

bool Constraints::HasTightWidth() const {
    return min.dx >= max.dx;
}

bool Constraints::HasTightHeight() const {
    return min.dy >= max.dy;
}

Constraints Constraints::Inset(int width, int height) const {
    int minw = min.dx;
    int deflatedMinWidth = GuardInf(minw, std::max(0, minw - width));
    int minh = min.dy;
    int deflatedMinHeight = GuardInf(minh, std::max(0, minh - height));
    Size min2{deflatedMinWidth, deflatedMinHeight};
    int maxw = max.dx;
    int maxh = max.dy;
    Size max2{
        std::max(deflatedMinWidth, GuardInf(maxw, maxw - width)),
        std::max(deflatedMinHeight, GuardInf(maxh, maxh - height)),
    };
    return Constraints{min2, max2};
}

bool Constraints::IsTight() const {
    return HasTightWidth() && HasTightHeight();
}

Constraints Constraints::Loosen() const {
    return Constraints{Size{}, max};
}

Constraints Constraints::LoosenHeight() const {
    return Constraints{Size{min.dx, 0}, max};
}

Constraints Constraints::LoosenWidth() const {
    return Constraints{Size{0, min.dy}, max};
}

Constraints Constraints::TightenHeight(int height) const {
    Constraints bc = *this;
    bc.min.dy = ClampI(height, bc.min.dy, bc.max.dy);
    bc.max.dy = bc.min.dy;
    return bc;
}

Constraints Constraints::TightenWidth(int width) const {
    Constraints bc = *this;

    bc.min.dx = ClampI(width, bc.min.dx, bc.max.dx);
    bc.max.dx = bc.min.dx;
    return bc;
}

void ILayout::SetVisibility(Visibility newVisibility) {
    visibility = newVisibility;
}

Visibility ILayout::GetVisibility() {
    return visibility;
}

void ILayout::SetBounds(Rect bounds) {
    lastBounds = bounds;
}

// padding.go

static Kind paddingKind = "padding";

int Padding::LayoutChildCount() {
    return child ? 1 : 0;
}

ILayout* Padding::LayoutChildAt(int) {
    return child;
}

Padding::Padding(ILayout* childIn, const Insets& insetsIn) : insets(insetsIn) {
    kind = paddingKind;
    child = childIn;
}

Padding::~Padding() {
    delete child;
}

// ILayout
Size Padding::Layout(const Constraints bc) {
    if (gEnableDebugLayout) {
        dbglayout(StrL("Padding::Layout() "));
        LogConstraints(bc, StrL("\n"));
    }

    auto hinset = insets.left + insets.right;
    auto vinset = insets.top + insets.bottom;
    if (!child) {
        childSize = {0, 0};
        return bc.Constrain({hinset, vinset});
    }

    auto innerConstraints = bc.Inset(hinset, vinset);
    childSize = child->Layout(innerConstraints);
    return bc.Constrain(Size{
        childSize.dx + hinset,
        childSize.dy + vinset,
    });
}

int Padding::MinIntrinsicHeight(int width) {
    auto hinset = insets.left + insets.right;
    auto vinset = insets.top + insets.bottom;
    if (!child) {
        return vinset;
    }
    int innerW = GuardInf(width, std::max(0, width - hinset));
    return child->MinIntrinsicHeight(innerW) + vinset;
}

int Padding::MinIntrinsicWidth(int height) {
    auto hinset = insets.left + insets.right;
    auto vinset = insets.top + insets.bottom;
    if (!child) {
        return hinset;
    }
    int innerH = GuardInf(height, std::max(0, height - vinset));
    return child->MinIntrinsicWidth(innerH) + hinset;
}

void Padding::SetBounds(Rect bounds) {
    if (gEnableDebugLayout) {
        dbglayout(fmt("Padding:SetBounds() %d,%d - %d, %d\n", bounds.x, bounds.y, bounds.dx, bounds.dy));
    }
    lastBounds = bounds;
    if (!child) {
        return;
    }
    bounds.x += insets.left;
    bounds.y += insets.top;
    bounds.dx = std::max(0, bounds.dx - (insets.right + insets.left));
    bounds.dy = std::max(0, bounds.dy - (insets.bottom + insets.top));
    child->SetBounds(bounds);
}

static void DeleteChildLayouts(Vec<boxElementInfo>& children) {
    for (auto& c : children) {
        delete c.layout;
    }
}

// vbox.go

static Kind kindVBox = "vbox";

VBox::VBox() {
    kind = kindVBox;
}

VBox::~VBox() {
    DeleteChildLayouts(children);
}

int VBox::LayoutChildCount() {
    return len(children);
}

ILayout* VBox::LayoutChildAt(int idx) {
    return children[idx].layout;
}

int VBox::ChildrenCount() const {
    return len(children);
}

static boxElementInfo& AddBoxChild(ILayout* self, Vec<boxElementInfo>& children, ILayout* child, int flex) {
    if (LayoutTreeContains(child, self)) {
        ReportIf(true);
        return gRefusedBoxElement;
    }
    boxElementInfo v{};
    v.layout = child;
    v.flex = flex;
    VecAppend(children, v);
    auto n = len(children);
    return children[n - 1];
}

static int CountNonCollapsed(const Vec<boxElementInfo>& children) {
    int n = 0;
    for (const auto& c : children) {
        if (!IsCollapsed(c.layout)) {
            n++;
        }
    }
    return n;
}

int VBox::NonCollapsedChildrenCount() {
    return CountNonCollapsed(children);
}

static int updateFlex(Vec<boxElementInfo>& children, MainAxisAlign alignMain) {
    if (alignMain == MainAxisAlign::Homogeneous) {
        return 0;
    }
    int totalFlex = 0;
    for (auto& i : children) {
        if (!IsCollapsed(i.layout)) {
            totalFlex += i.flex;
        }
    }
    return totalFlex;
}

// where a child of size sz sits inside its cell
static Rect AlignInCell(const Rect& cell, Size sz, CrossAxisAlign alignH, CrossAxisAlign alignV) {
    Rect r{cell.x, cell.y, sz.dx, sz.dy};
    switch (alignH) {
        case CrossAxisAlign::Stretch:
            r.dx = cell.dx;
            break;
        case CrossAxisAlign::CrossCenter:
            r.x += (cell.dx - sz.dx) / 2;
            break;
        case CrossAxisAlign::CrossEnd:
            r.x += cell.dx - sz.dx;
            break;
        case CrossAxisAlign::CrossStart:
            break;
    }
    switch (alignV) {
        case CrossAxisAlign::Stretch:
            r.dy = cell.dy;
            break;
        case CrossAxisAlign::CrossCenter:
            r.y += (cell.dy - sz.dy) / 2;
            break;
        case CrossAxisAlign::CrossEnd:
            r.y += cell.dy - sz.dy;
            break;
        case CrossAxisAlign::CrossStart:
            break;
    }
    return r;
}

// ILayout
Size VBox::Layout(const Constraints bc) {
    auto n = ChildrenCount();
    int count = NonCollapsedChildrenCount();
    if (count == 0) {
        totalHeight = 0;
        return bc.Constrain(Size{});
    }
    totalFlex = updateFlex(children, alignMain);

    dbglayout(fmt("VBox::Layout() %d children, %d totalFlex ", n, totalFlex));
    LogConstraints(bc, StrL("\n"));

    // Determine the constraints for layout of child elements.
    auto cbc = bc;

    if (alignMain == MainAxisAlign::Homogeneous) {
        if (cbc.HasBoundedHeight()) {
            int childDy = Scale(cbc.max.dy, 1, count) - Scale(gap, count - 1, count);
            cbc = cbc.TightenHeight(std::max(childDy, 0));
        } else {
            cbc.min.dy = 0;
            cbc.max.dy = Inf;
        }
    } else {
        cbc.min.dy = 0;
        cbc.max.dy = Inf;
    }

    if (alignCross == CrossAxisAlign::Stretch) {
        if (cbc.HasBoundedWidth()) {
            cbc = cbc.TightenWidth(cbc.max.dx);
        } else {
            cbc = cbc.TightenWidth(MinIntrinsicWidth(Inf));
        }
    } else {
        cbc = cbc.LoosenWidth();
    }
    auto height = 0;
    auto width = 0;
    ILayout* previous = nullptr;

    for (int i = 0; i < n; i++) {
        auto& v = children[i];
        if (IsCollapsed(v.layout)) {
            continue;
        }
        if (previous) {
            height += gap;
        }
        previous = v.layout;

        // Perform layout of the element.  Track impact on width and height.
        auto size = v.layout->Layout(cbc);
        v.size = size;
        height += size.dy;
        width = std::max(width, size.dx);
    }
    totalHeight = height;

    // Need to adjust width to any widgets that have flex
    if (totalFlex > 0) {
        auto extraHeight = 0;
        if (bc.HasBoundedHeight() && bc.max.dy > totalHeight) {
            extraHeight = bc.max.dy - totalHeight;
        } else if (bc.min.dy > totalHeight) {
            extraHeight = bc.min.dy - totalHeight;
        }

        if (extraHeight > 0) {
            for (auto& v : children) {
                // collapsed children are excluded from totalFlex, so they must
                // not receive any of the extra height either
                if (v.flex > 0 && !IsCollapsed(v.layout)) {
                    auto oldHeight = v.size.dy;
                    auto extra = Scale(extraHeight, v.flex, totalFlex);
                    auto fbc = cbc.TightenHeight(v.size.dy + extra);
                    auto size = v.layout->Layout(fbc);
                    v.size = size;
                    totalHeight += size.dy - oldHeight;
                    height += size.dy - oldHeight;
                }
            }
        }
    }

    // Content overflows the available height: shrink flex children so that
    // fixed-size siblings aren't pushed past the edge and clipped. Symmetric
    // to the grow case above; non-flex children keep their size, and
    // WindowBase::Layout clamps each flex child to the tightened height.
    if (totalFlex > 0 && bc.HasBoundedHeight() && totalHeight > bc.max.dy) {
        int deficit = totalHeight - bc.max.dy;
        for (auto& v : children) {
            if (v.flex <= 0 || IsCollapsed(v.layout)) {
                continue;
            }
            int oldHeight = v.size.dy;
            int nh = std::max(oldHeight - Scale(deficit, v.flex, totalFlex), 0);
            auto fbc = cbc.TightenHeight(nh);
            auto size = v.layout->Layout(fbc);
            v.size = size;
            totalHeight += size.dy - oldHeight;
            height += size.dy - oldHeight;
        }
    }

    if (alignCross == CrossAxisAlign::Stretch) {
        return bc.Constrain(Size{cbc.min.dx, height});
    }

    if (totalFlex > 0) {
        width = 0;
        for (const auto& v : children) {
            if (!IsCollapsed(v.layout)) {
                width = std::max(width, v.size.dx);
            }
        }
    }

    return bc.Constrain(Size{width, height});
}

int VBox::MinIntrinsicWidth(int height) {
    int count = NonCollapsedChildrenCount();
    if (count == 0) {
        return 0;
    }
    if (alignMain == MainAxisAlign::Homogeneous) {
        int childDy = Scale(height, 1, count) - Scale(gap, count - 1, count);
        height = GuardInf(height, std::max(childDy, 0));
    } else {
        height = Inf;
    }
    int size = 0;
    for (auto& v : children) {
        if (!IsCollapsed(v.layout)) {
            size = std::max(size, v.layout->MinIntrinsicWidth(height));
        }
    }
    return size;
}

int VBox::MinIntrinsicHeight(int width) {
    int count = NonCollapsedChildrenCount();
    if (count == 0) {
        return 0;
    }
    int size = 0;
    if (alignMain == MainAxisAlign::Homogeneous) {
        for (auto& v : children) {
            if (!IsCollapsed(v.layout)) {
                size = std::max(size, v.layout->MinIntrinsicHeight(width));
            }
        }
        size *= count;
    } else {
        for (auto& v : children) {
            if (!IsCollapsed(v.layout)) {
                size += v.layout->MinIntrinsicHeight(width);
            }
        }
    }
    return size + (gap * (count - 1));
}

void VBox::SetBounds(Rect bounds) {
    lastBounds = bounds;

    auto n = ChildrenCount();
    int count = NonCollapsedChildrenCount();
    if (count == 0) {
        return;
    }
    dbglayout(fmt("VBox:SetBounds() %d,%d - %d, %d %d children\n", bounds.x, bounds.y, bounds.dx, bounds.dy, n));

    if (alignMain == MainAxisAlign::Homogeneous) {
        auto dy = bounds.dy + gap;
        int visibleIdx = 0;
        for (int i = 0; i < n; i++) {
            auto& v = children[i];
            if (IsCollapsed(v.layout)) {
                continue;
            }
            auto y1 = bounds.y + Scale(dy, visibleIdx, count);
            auto y2 = bounds.y + Scale(dy, visibleIdx + 1, count) - gap;
            SetBoundsForChild(i, v.layout, bounds.x, y1, bounds.Right(), y2);
            visibleIdx++;
        }
        return;
    }

    // Adjust the bounds for main-axis alignment and add any distributed free
    // space to the requested inter-child gap.
    auto between = gap;
    if (totalFlex == 0) {
        switch (alignMain) {
            case MainAxisAlign::MainStart:
                // Do nothing
                break;
            case MainAxisAlign::MainCenter:
                bounds.y += (bounds.dy - totalHeight) / 2;
                break;
            case MainAxisAlign::MainEnd:
                bounds.y = bounds.Bottom() - totalHeight;
                break;
            case MainAxisAlign::SpaceBetween:
                if (count > 1) {
                    int l = (bounds.dy - totalHeight);
                    between += Scale(l, 1, i64(count) - 1);
                } else {
                    // There are no controls between which to put the extra space.
                    // The following essentially convert SpaceBetween to SpaceAround
                    bounds.y += (bounds.dy - totalHeight) / 2;
                }
                break;
        }
    }

    // Position all of the child controls.
    auto posY = bounds.y;
    ILayout* previous = nullptr;
    for (int i = 0; i < n; i++) {
        auto& v = children[i];
        if (IsCollapsed(v.layout)) {
            continue;
        }
        if (previous) {
            posY += IsPacked(alignMain) ? gap : between;
        }
        previous = v.layout;

        auto dy = v.size.dy;
        SetBoundsForChild(i, v.layout, bounds.x, posY, bounds.Right(), posY + dy);
        posY += dy;
    }
}

void VBox::SetBoundsForChild(int i, ILayout* v, int posX, int posY, int posX2, int posY2) const {
    auto dx = children[i].size.dx;
    Rect r{};
    switch (alignCross) {
        case CrossAxisAlign::CrossStart:
            r = Rect{
                Point{posX, posY},
                Point{posX + dx, posY2},
            };
            break;
        case CrossAxisAlign::CrossCenter:
            r = Rect{
                Point{posX + ((posX2 - posX - dx) / 2), posY},
                Point{posX + ((posX2 - posX + dx) / 2), posY2},
            };
            break;
        case CrossAxisAlign::CrossEnd:
            r = Rect{
                Point{posX2 - dx, posY},
                Point{posX2, posY2},
            };
            break;
        case CrossAxisAlign::Stretch:
            r = Rect{
                Point{posX, posY},
                Point{posX2, posY2},
            };
            break;
    }
    v->SetBounds(r);
}

boxElementInfo& VBox::AddChild(ILayout* child, int flex) {
    return AddBoxChild(this, children, child, flex);
}

boxElementInfo& VBox::AddChild(ILayout* child) {
    return AddChild(child, 0);
}

// hbox.go
static Kind kindHBox = "hbox";

HBox::HBox() {
    kind = kindHBox;
}

int HBox::LayoutChildCount() {
    return len(children);
}

ILayout* HBox::LayoutChildAt(int idx) {
    return children[idx].layout;
}

HBox::~HBox() {
    DeleteChildLayouts(children);
}

int HBox::ChildrenCount() const {
    return len(children);
}

int HBox::NonCollapsedChildrenCount() {
    return CountNonCollapsed(children);
}

Size HBox::Layout(const Constraints bc) {
    auto n = ChildrenCount();
    int count = NonCollapsedChildrenCount();
    if (count == 0) {
        totalWidth = 0;
        return bc.Constrain(Size{});
    }
    totalFlex = updateFlex(children, alignMain);
    dbglayout(fmt("HBox::Layout() %d children, %d totalFlex ", n, totalFlex));
    LogConstraints(bc, StrL("\n"));

    // Determine the constraints for layout of child elements.
    auto cbc = bc;
    if (alignMain == MainAxisAlign::Homogeneous) {
        if (cbc.HasBoundedWidth()) {
            auto maxw = cbc.max.dx;
            int childDx = Scale(maxw, 1, count) - Scale(gap, count - 1, count);
            cbc = cbc.TightenWidth(std::max(childDx, 0));
        } else {
            cbc.min.dx = 0;
            cbc.max.dx = Inf;
        }
    } else {
        cbc.min.dx = 0;
        cbc.max.dx = Inf;
    }

    if (alignCross == CrossAxisAlign::Stretch) {
        if (cbc.HasBoundedHeight()) {
            cbc = cbc.TightenHeight(cbc.max.dy);
        } else {
            cbc = cbc.TightenHeight(MinIntrinsicHeight(Inf));
        }
    } else {
        cbc = cbc.LoosenHeight();
    }
    auto width = 0;
    auto height = 0;
    ILayout* previous = nullptr;

    for (int i = 0; i < n; i++) {
        auto& v = children[i];
        if (IsCollapsed(v.layout)) {
            continue;
        }
        if (previous) {
            width += gap;
        }
        previous = v.layout;

        // Perform layout of the element.  Track impact on width and height.
        auto size = v.layout->Layout(cbc);
        v.size = size;
        width += size.dx;
        height = std::max(height, size.dy);
    }
    totalWidth = width;

    // Need to adjust height to any widgets that have flex
    int extraWidth = 0;
    if (totalFlex > 0) {
        if (bc.HasBoundedWidth() && bc.max.dx > totalWidth) {
            extraWidth = bc.max.dx - totalWidth;
        } else if (bc.min.dx > totalWidth) {
            extraWidth = bc.min.dx - totalWidth;
        }
    }
    if (extraWidth > 0) {
        for (int i = 0; i < n; i++) {
            auto& v = children[i];
            if (v.flex <= 0 || IsCollapsed(v.layout)) {
                continue;
            }
            auto oldWidth = v.size.dx;
            // each flex child keeps its natural width plus its share of the extra
            // (matching VBox); Scale(oldWidth + extraWidth, ...) under-fills when
            // flex children have non-zero natural widths
            auto extra = Scale(extraWidth, v.flex, totalFlex);
            auto fbc = cbc.TightenWidth(v.size.dx + extra);
            auto size = v.layout->Layout(fbc);
            v.size = size;
            totalWidth += size.dx - oldWidth;
            width += size.dx - oldWidth;
        }
    }

    // Content overflows the available width: shrink flex children so that
    // fixed-size siblings (e.g. a browse button) aren't pushed past the edge
    // and clipped. Symmetric to the grow case above; non-flex children keep
    // their size, and WindowBase::Layout clamps each flex child to the tightened width.
    if (totalFlex > 0 && bc.HasBoundedWidth() && totalWidth > bc.max.dx) {
        int deficit = totalWidth - bc.max.dx;
        for (int i = 0; i < n; i++) {
            auto& v = children[i];
            if (v.flex <= 0 || IsCollapsed(v.layout)) {
                continue;
            }
            int oldWidth = v.size.dx;
            int nw = std::max(oldWidth - Scale(deficit, v.flex, totalFlex), 0);
            auto fbc = cbc.TightenWidth(nw);
            auto size = v.layout->Layout(fbc);
            v.size = size;
            totalWidth += size.dx - oldWidth;
            width += size.dx - oldWidth;
        }
    }

    if (alignCross == CrossAxisAlign::Stretch) {
        return bc.Constrain(Size{width, std::max(cbc.min.dy, minDy)});
    }
    if (totalFlex > 0) {
        height = 0;
        for (const auto& v : children) {
            if (!IsCollapsed(v.layout)) {
                height = std::max(height, v.size.dy);
            }
        }
    }
    return bc.Constrain(Size{width, std::max(height, minDy)});
}

int HBox::MinIntrinsicHeight(int width) {
    int count = NonCollapsedChildrenCount();
    if (count == 0) {
        return 0;
    }

    if (alignMain == MainAxisAlign::Homogeneous) {
        int childDx = Scale(width, 1, count) - Scale(gap, count - 1, count);
        width = GuardInf(width, std::max(childDx, 0));
    } else {
        width = Inf;
    }
    int size = minDy;
    for (auto& v : children) {
        if (!IsCollapsed(v.layout)) {
            size = std::max(size, v.layout->MinIntrinsicHeight(width));
        }
    }
    return size;
}

int HBox::MinIntrinsicWidth(int height) {
    int count = NonCollapsedChildrenCount();
    if (count == 0) {
        return 0;
    }

    int size = 0;
    if (alignMain == MainAxisAlign::Homogeneous) {
        for (auto& v : children) {
            if (IsCollapsed(v.layout)) {
                continue;
            }
            size = std::max(size, v.layout->MinIntrinsicWidth(height));
        }
        size *= count;
    } else {
        for (auto& v : children) {
            if (!IsCollapsed(v.layout)) {
                size += v.layout->MinIntrinsicWidth(height);
            }
        }
    }
    return size + (gap * (count - 1));
}

// mirror a child's x against the original HBox so MainStart packs to the right
static int MirrorX(const Rect& box, int x, int dx) {
    return box.x + box.dx - (x - box.x) - dx;
}

void HBox::SetBounds(Rect bounds) {
    dbglayout(fmt("HBox:SetBounds() %d,%d - %d, %d\n", bounds.x, bounds.y, bounds.dx, bounds.dy));
    lastBounds = bounds;
    Rect box = bounds;
    auto n = ChildrenCount();
    int count = NonCollapsedChildrenCount();
    if (count == 0) {
        return;
    }

    if (alignMain == MainAxisAlign::Homogeneous) {
        auto dx = bounds.dx + gap;
        int visibleIdx = 0;
        for (int i = 0; i < n; i++) {
            auto* v = children[i].layout;
            if (IsCollapsed(v)) {
                continue;
            }
            auto x1 = bounds.x + Scale(dx, visibleIdx, count);
            auto x2 = bounds.x + Scale(dx, visibleIdx + 1, count) - gap;
            if (rtl) {
                int w = x2 - x1;
                x1 = MirrorX(box, x1, w);
                x2 = x1 + w;
            }
            SetBoundsForChild(i, v, x1, bounds.y, x2, bounds.Bottom());
            visibleIdx++;
        }
        return;
    }

    // Adjust the bounds for main-axis alignment and add any distributed free
    // space to the requested inter-child gap.
    auto between = gap;
    if (totalFlex == 0) {
        switch (alignMain) {
            case MainAxisAlign::MainStart:
                // Do nothing
                break;
            case MainAxisAlign::MainCenter:
                bounds.x += (bounds.dx - totalWidth) / 2;
                break;
            case MainAxisAlign::MainEnd:
                bounds.x = bounds.Right() - totalWidth;
                break;
            case MainAxisAlign::SpaceBetween:
                if (count > 1) {
                    auto eg = (bounds.dx - totalWidth);
                    between += Scale(eg, 1, i64(count) - 1);
                } else {
                    // There are no controls between which to put the extra space.
                    // The following essentially convert SpaceBetween to SpaceAround
                    bounds.x += (bounds.dx - totalWidth) / 2;
                }
                break;
        }
    }

    // Position all of the child controls.
    auto posX = bounds.x;
    ILayout* previous = nullptr;
    for (int i = 0; i < n; i++) {
        auto& v = children[i];
        // Layout() skipped it, so v.size is stale: position it and posX would
        // both be wrong (VBox::SetBounds has always done this)
        if (IsCollapsed(v.layout)) {
            continue;
        }
        if (previous) {
            posX += IsPacked(alignMain) ? gap : between;
        }
        previous = v.layout;

        auto dx = children[i].size.dx;
        int x1 = posX;
        int x2 = posX + dx;
        if (rtl) {
            x1 = MirrorX(box, posX, dx);
            x2 = x1 + dx;
        }
        SetBoundsForChild(i, v.layout, x1, bounds.y, x2, bounds.Bottom());
        posX += dx;
    }
}

void HBox::SetBoundsForChild(int i, ILayout* v, int posX, int posY, int posX2, int posY2) const {
    auto dy = children[i].size.dy;
    switch (alignCross) {
        case CrossAxisAlign::CrossStart:
            v->SetBounds(Rect{
                Point{posX, posY},
                Point{posX2, posY + dy},
            });
            break;
        case CrossAxisAlign::CrossCenter:
            v->SetBounds(Rect{
                Point{posX, posY + ((posY2 - posY - dy) / 2)},
                Point{posX2, posY + ((posY2 - posY + dy) / 2)},
            });
            break;
        case CrossAxisAlign::CrossEnd:
            v->SetBounds(Rect{
                Point{posX, posY2 - dy},
                Point{posX2, posY2},
            });
            break;
        case CrossAxisAlign::Stretch:
            v->SetBounds(Rect{
                Point{posX, posY},
                Point{posX2, posY2},
            });
            break;
    }
}

boxElementInfo& HBox::AddChild(ILayout* child, int flex) {
    return AddBoxChild(this, children, child, flex);
}

boxElementInfo& HBox::AddChild(ILayout* child) {
    return AddChild(child, 0);
}

// align.go

static Kind kindAlign = "align";

Align::Align(ILayout* c) {
    Child = c;
    kind = kindAlign;
}

int Align::LayoutChildCount() {
    return Child ? 1 : 0;
}

ILayout* Align::LayoutChildAt(int) {
    return Child;
}

Align::~Align() {
    delete Child;
}

// ILayout
Size Align::Layout(const Constraints bc) {
    dbglayout(StrL("Align::Layout() "));
    LogConstraints(bc, StrL("\n"));

    Size size = Child->Layout(bc.Loosen());
    childSize = size;
    return bc.Constrain(size);
}

int Align::MinIntrinsicHeight(int width) {
    return Child->MinIntrinsicHeight(width);
}

int Align::MinIntrinsicWidth(int height) {
    return Child->MinIntrinsicWidth(height);
}

void Align::SetBounds(Rect bounds) {
    if (gEnableDebugLayout) {
        dbglayout(fmt("Align:SetBounds() %d,%d - %d, %d\n", bounds.x, bounds.y, bounds.dx, bounds.dy));
    }

    lastBounds = bounds;
    if (!Child) {
        return;
    }
    int cw = childSize.dx;
    int ch = childSize.dy;
    i64 tw = AlignEnd - AlignStart;
    int x = bounds.x + Scale(bounds.dx - cw, HAlign - AlignStart, tw);
    int y = bounds.y + Scale(bounds.dy - ch, VAlign - AlignStart, tw);
    Rect b{Point{x, y}, Point{x + cw, y + ch}};
    Child->SetBounds(b);
}

//--- Table

static Kind kindTable = "table";

Table::Table() {
    kind = kindTable;
}

// owns every cell's child
Table::~Table() {
    RemoveAllCells();
}

int Table::CellIdx(int row, int col) const {
    if (ReportIf(row < 0 || row >= rows || col < 0 || col >= cols)) {
        CrashMe();
    }
    return (row * cols) + col;
}

void Table::SetSize(int nRows, int nCols) {
    if (ReportIf(nRows < 0 || nCols < 0 || (nCols > 0 && nRows > INT_MAX / nCols))) {
        return;
    }
    if (nRows == rows && nCols == cols) {
        return;
    }
    int nCells = nRows * nCols;
    if (nCells > 0 && !VecReserve(cells, nCells)) {
        return;
    }
    RemoveAllCells();
    rows = nRows;
    cols = nCols;
    VecClear(cells);
    TableCell empty;
    for (int i = 0; i < nCells; i++) {
        VecAppend(cells, empty);
    }
    VecClear(colWidths);
    VecClear(rowHeights);
}

void Table::MarkCovered(int row, int col, int rowSpan, int colSpan, bool covered) {
    for (int r = row; r < row + rowSpan; r++) {
        for (int c = col; c < col + colSpan; c++) {
            if (r == row && c == col) {
                continue;
            }
            TableCell& cell = cells[CellIdx(r, c)];
            cell.covered = covered;
        }
    }
}

// (row, col) is the cell's top-left; a spanning cell covers the ones to its
// right / below, which must stay empty
TableCell& Table::SetCell(int row, int col, ILayout* child, int rowSpan, int colSpan) {
    TableCell& cell = cells[CellIdx(row, col)];
    if (ReportIf(cell.covered || rowSpan < 1 || colSpan < 1 || rowSpan > rows - row || colSpan > cols - col)) {
        CrashMe();
    }
    for (int r = row; r < row + rowSpan; r++) {
        for (int c = col; c < col + colSpan; c++) {
            if (r == row && c == col) {
                continue;
            }
            const TableCell& target = cells[CellIdx(r, c)];
            bool wasCovered = r < row + cell.rowSpan && c < col + cell.colSpan;
            if (ReportIf(target.child || (target.covered && !wasCovered))) {
                CrashMe();
            }
        }
    }
    MarkCovered(row, col, cell.rowSpan, cell.colSpan, false);
    if (cell.child && cell.child != child) {
        delete cell.child;
    }
    cell.child = child;
    cell.rowSpan = rowSpan;
    cell.colSpan = colSpan;
    MarkCovered(row, col, rowSpan, colSpan, true);
    return cell;
}

TableCell* Table::CellAt(int row, int col) {
    if (row < 0 || row >= rows || col < 0 || col >= cols) {
        return nullptr;
    }
    return &cells[CellIdx(row, col)];
}

ILayout* Table::GetCell(int row, int col) {
    TableCell* cell = CellAt(row, col);
    return cell ? cell->child : nullptr;
}

void Table::RemoveAllCells() {
    for (int i = 0; i < len(cells); i++) {
        delete cells[i].child;
        cells[i] = TableCell{};
    }
}

int Table::LayoutChildCount() {
    int n = 0;
    for (const TableCell& c : cells) {
        if (c.child) {
            n++;
        }
    }
    return n;
}

ILayout* Table::LayoutChildAt(int idx) {
    int i = 0;
    for (TableCell& c : cells) {
        if (!c.child) {
            continue;
        }
        if (i == idx) {
            return c.child;
        }
        i++;
    }
    return nullptr;
}

static int TracksSize(Vec<int>& tracks, int start, int span, int gap) {
    if (span < 1) {
        return 0;
    }
    int size = 0;
    int n = 0;
    for (int i = start; i < start + span; i++) {
        if (tracks[i] <= 0) {
            continue;
        }
        if (n > 0) {
            size += gap;
        }
        size += tracks[i];
        n++;
    }
    return size;
}

// a cell spanning several tracks needs those tracks (plus the gaps between
// them) to be at least as big as the cell; grow them evenly if they aren't
static void GrowTracks(Vec<int>& tracks, int start, int span, int gap, int needed) {
    int have = TracksSize(tracks, start, span, gap);
    int missing = needed - have;
    if (missing <= 0) {
        return;
    }
    for (int i = 0; i < span; i++) {
        // the last track gets what rounding left over
        int add = missing / (span - i);
        tracks[start + i] += add;
        missing -= add;
    }
}

// where track idx starts, relative to the first track
static int TracksStart(Vec<int>& tracks, int idx, int gap) {
    int pos = 0;
    int n = 0;
    for (int i = 0; i < idx; i++) {
        if (tracks[i] <= 0) {
            continue;
        }
        if (n > 0) {
            pos += gap;
        }
        pos += tracks[i];
        n++;
    }
    if (n > 0 && idx < len(tracks) && tracks[idx] > 0) {
        pos += gap;
    }
    return pos;
}

// a column is as wide as its widest cell, a row as tall as its tallest. Cells
// that span several tracks are applied afterwards, so they only stretch the
// tracks they span when what those already give them isn't enough
void Table::Measure() {
    VecClear(colWidths);
    VecAppendBlanks(colWidths, cols);
    VecClear(rowHeights);
    VecAppendBlanks(rowHeights, rows);

    Constraints loose = ExpandInf();
    for (int row = 0; row < rows; row++) {
        for (int col = 0; col < cols; col++) {
            TableCell& cell = cells[CellIdx(row, col)];
            cell.childSize = {0, 0};
            if (!cell.child || IsCollapsed(cell.child)) {
                continue;
            }
            cell.childSize = cell.child->Layout(loose);
            if (cell.colSpan == 1) {
                colWidths[col] = std::max(colWidths[col], cell.childSize.dx);
            }
            if (cell.rowSpan == 1) {
                rowHeights[row] = std::max(rowHeights[row], cell.childSize.dy);
            }
        }
    }

    for (int row = 0; row < rows; row++) {
        for (int col = 0; col < cols; col++) {
            TableCell& cell = cells[CellIdx(row, col)];
            if (!cell.child || IsCollapsed(cell.child)) {
                continue;
            }
            if (cell.colSpan > 1) {
                GrowTracks(colWidths, col, cell.colSpan, colGap, cell.childSize.dx);
            }
            if (cell.rowSpan > 1) {
                GrowTracks(rowHeights, row, cell.rowSpan, rowGap, cell.childSize.dy);
            }
        }
    }
}

Size Table::TotalSize() {
    int dx = padding.left + padding.right + TracksSize(colWidths, 0, cols, colGap);
    int dy = padding.top + padding.bottom + TracksSize(rowHeights, 0, rows, rowGap);
    return {dx, dy};
}

int Table::MinIntrinsicHeight(int) {
    Measure();
    return TotalSize().dy;
}

int Table::MinIntrinsicWidth(int) {
    Measure();
    return TotalSize().dx;
}

Size Table::Layout(Constraints bc) {
    Measure();
    return bc.Constrain(TotalSize());
}

int Table::ColWidth(int col) {
    if (col < 0 || col >= len(colWidths)) {
        return 0;
    }
    return colWidths[col];
}

int Table::RowHeight(int row) {
    if (row < 0 || row >= len(rowHeights)) {
        return 0;
    }
    return rowHeights[row];
}

Rect Table::ContentRect() {
    Rect r = lastBounds;
    r.SubTB(padding.top, padding.bottom);
    r.SubLR(padding.left, padding.right);
    return r;
}

// in the same coords SetBounds() was given
Rect Table::CellRect(int row, int col) {
    TableCell* cell = CellAt(row, col);
    if (!cell || len(colWidths) != cols || len(rowHeights) != rows) {
        return {};
    }
    Rect content = ContentRect();
    int x = content.x + TracksStart(colWidths, col, colGap);
    int y = content.y + TracksStart(rowHeights, row, rowGap);
    int dx = TracksSize(colWidths, col, cell->colSpan, colGap);
    int dy = TracksSize(rowHeights, row, cell->rowSpan, rowGap);
    if (rtl) {
        x = content.x + content.Right() - (x + dx);
    }
    return {x, y, dx, dy};
}

static void ComputeTrackStarts(const Vec<int>& tracks, int gap, Vec<int>& out) {
    int nTracks = len(tracks);
    VecClear(out);
    VecAppendBlanks(out, nTracks);
    int pos = 0;
    int nonEmpty = 0;
    for (int i = 0; i < nTracks; i++) {
        if (tracks[i] > 0) {
            if (nonEmpty > 0) {
                pos += gap;
            }
            out[i] = pos;
            pos += tracks[i];
            nonEmpty++;
        } else {
            out[i] = pos;
        }
    }
}

void Table::SetBounds(Rect r) {
    lastBounds = r;
    if (len(colWidths) != cols || len(rowHeights) != rows) {
        // SetBounds() without a preceding Layout()
        Measure();
    }
    int savedLastCol = cols > 0 ? colWidths[cols - 1] : 0;
    Rect content = ContentRect();
    int extraDx = content.dx - TracksSize(colWidths, 0, cols, colGap);
    if (extraDx > 0 && cols > 0) {
        colWidths[cols - 1] += extraDx;
    }
    Vec<int> colX;
    Vec<int> rowY;
    ComputeTrackStarts(colWidths, colGap, colX);
    ComputeTrackStarts(rowHeights, rowGap, rowY);
    for (int row = 0; row < rows; row++) {
        for (int col = 0; col < cols; col++) {
            TableCell& cell = cells[CellIdx(row, col)];
            if (!cell.child || IsCollapsed(cell.child)) {
                continue;
            }
            int x = content.x + colX[col];
            int y = content.y + rowY[row];
            int dx = cell.colSpan == 1 ? colWidths[col] : TracksSize(colWidths, col, cell.colSpan, colGap);
            int dy = cell.rowSpan == 1 ? rowHeights[row] : TracksSize(rowHeights, row, cell.rowSpan, rowGap);
            Rect cellRc{x, y, dx, dy};
            Rect rc = AlignInCell(cellRc, cell.childSize, cell.alignH, cell.alignV);
            if (rtl) {
                rc.x = content.x + content.Right() - rc.Right();
            }
            cell.child->SetBounds(rc);
        }
    }
    if (cols > 0) {
        colWidths[cols - 1] = savedLastCol;
    }
}

Size LayoutToSize(ILayout* layout, const Size size) {
    dbglayout(fmt("\nLayoutToSize() %d,%d\n", size.dx, size.dy));
    auto c = Tight(size);
    auto newSize = layout->Layout(c);
    Rect bounds{0, 0, newSize.dx, newSize.dy};
    layout->SetBounds(bounds);
    return newSize;
}

Insets DefaultInsets() {
    const int padding = 8;
    return Insets{padding, padding, padding, padding};
}

// DpiScaledInsets has 1-, 2-, and 4-value overloads only (no 3-value form) so a
// mistaken top/right/bottom call without left fails at compile time.
static Insets DpiScaledInsetsAll(int top, int right, int bottom, int left) {
    ReportIf(top < 0);
    ReportIf(right < 0);
    ReportIf(bottom < 0);
    ReportIf(left < 0);
    return {DpiScale(top), DpiScale(right), DpiScale(bottom), DpiScale(left)};
}

Insets DpiScaledInsets(int uniform) {
    return DpiScaledInsetsAll(uniform, uniform, uniform, uniform);
}

Insets DpiScaledInsets(int topBottom, int leftRight) {
    return DpiScaledInsetsAll(topBottom, leftRight, topBottom, leftRight);
}

Insets DpiScaledInsets(int top, int right, int bottom, int left) {
    return DpiScaledInsetsAll(top, right, bottom, left);
}

static Kind kindSpacer = "spacer";

Spacer::Spacer(int dx, int dy) {
    kind = kindSpacer;
    this->dx = dx;
    this->dy = dy;
}

Spacer::~Spacer() {
    // do nothing
}

Size Spacer::Layout(const Constraints bc) {
    // do nothing
    return bc.Constrain({dx, dy});
}

int Spacer::MinIntrinsicHeight(int /*width*/) {
    return dy;
}
int Spacer::MinIntrinsicWidth(int /*height*/) {
    return dx;
}
void Spacer::SetBounds(Rect bounds) {
    // a Spacer paints nothing, but callers that use it as a layout slot (e.g.
    // the AI chat panel positions its lazily-created webview into the slot) read
    // lastBounds, so record it
    lastBounds = bounds;
}

//--- Overlay

static Kind kindOverlay = "overlay";

Overlay::Overlay() {
    kind = kindOverlay;
}

Overlay::~Overlay() {
    for (auto& c : children) {
        delete c.child;
    }
}

int Overlay::LayoutChildCount() {
    return len(children);
}

ILayout* Overlay::LayoutChildAt(int idx) {
    return children[idx].child;
}

static OverlayChild gRefusedOverlayChild;

OverlayChild& Overlay::AddChild(ILayout* child, CrossAxisAlign alignH, CrossAxisAlign alignV) {
    if (LayoutTreeContains(child, this)) {
        ReportIf(true);
        return gRefusedOverlayChild;
    }
    OverlayChild v{};
    v.child = child;
    v.alignH = alignH;
    v.alignV = alignV;
    VecAppend(children, v);
    return children[len(children) - 1];
}

OverlayChild& Overlay::AddChild(ILayout* child) {
    return AddChild(child, CrossAxisAlign::Stretch, CrossAxisAlign::Stretch);
}

// each child is measured loosely; the overlay is as large as the largest one
Size Overlay::Layout(const Constraints bc) {
    Size maxSz{};
    Constraints loose = bc.Loosen();
    for (auto& c : children) {
        if (!c.child || IsCollapsed(c.child)) {
            c.size = {};
            continue;
        }
        c.size = c.child->Layout(loose);
        maxSz.dx = std::max(maxSz.dx, c.size.dx);
        maxSz.dy = std::max(maxSz.dy, c.size.dy);
    }
    return bc.Constrain(maxSz);
}

int Overlay::MinIntrinsicHeight(int width) {
    int h = 0;
    for (auto& c : children) {
        if (c.child && !IsCollapsed(c.child)) {
            h = std::max(h, c.child->MinIntrinsicHeight(width));
        }
    }
    return h;
}

int Overlay::MinIntrinsicWidth(int height) {
    int w = 0;
    for (auto& c : children) {
        if (c.child && !IsCollapsed(c.child)) {
            w = std::max(w, c.child->MinIntrinsicWidth(height));
        }
    }
    return w;
}

// Stretch children are re-measured to the overlay size; others sit inside it
void Overlay::SetBounds(Rect bounds) {
    lastBounds = bounds;
    for (auto& c : children) {
        if (!c.child || IsCollapsed(c.child)) {
            continue;
        }
        Size sz = c.size;
        bool stretchH = c.alignH == CrossAxisAlign::Stretch;
        bool stretchV = c.alignV == CrossAxisAlign::Stretch;
        if (stretchH) {
            sz.dx = bounds.dx;
        }
        if (stretchV) {
            sz.dy = bounds.dy;
        }
        if (stretchH || stretchV) {
            c.size = c.child->Layout(Tight(sz));
            sz = c.size;
        }
        c.child->SetBounds(AlignInCell(bounds, sz, c.alignH, c.alignV));
    }
}

//--- Wrap

static Kind kindWrap = "wrap";

Wrap::Wrap() {
    kind = kindWrap;
}

Wrap::~Wrap() {
    DeleteChildLayouts(children);
}

int Wrap::LayoutChildCount() {
    return len(children);
}

ILayout* Wrap::LayoutChildAt(int idx) {
    return children[idx].layout;
}

int Wrap::ChildrenCount() const {
    return len(children);
}

boxElementInfo& Wrap::AddChild(ILayout* child, int flex) {
    if (LayoutTreeContains(child, this)) {
        ReportIf(true);
        return gRefusedBoxElement;
    }
    boxElementInfo v{};
    v.layout = child;
    v.flex = flex;
    VecAppend(children, v);
    return children[len(children) - 1];
}

boxElementInfo& Wrap::AddChild(ILayout* child) {
    return AddChild(child, 0);
}

// greedy wrap of already-measured children into rows that fit maxWidth
void Wrap::PackRows(int maxWidth) {
    VecReset(rows);
    int n = ChildrenCount();
    Row cur{};
    bool have = false;
    for (int i = 0; i < n; i++) {
        auto& v = children[i];
        if (!v.layout || IsCollapsed(v.layout)) {
            continue;
        }
        int nextW = have ? (cur.width + colGap + v.size.dx) : v.size.dx;
        if (have && maxWidth < Inf && nextW > maxWidth) {
            VecAppend(rows, cur);
            cur = {};
            have = false;
        }
        if (!have) {
            cur.start = i;
            cur.count = 1;
            cur.width = v.size.dx;
            cur.height = v.size.dy;
            have = true;
        } else {
            cur.count = i - cur.start + 1;
            cur.width = nextW;
            cur.height = std::max(cur.height, v.size.dy);
        }
    }
    if (have) {
        VecAppend(rows, cur);
    }
}

Size Wrap::Layout(const Constraints bc) {
    VecReset(rows);
    int n = ChildrenCount();
    if (n == 0) {
        return bc.Constrain(Size{});
    }

    // first pass: natural size of each child (unbounded width, like HBox)
    Constraints cbc = bc;
    cbc.min.dx = 0;
    cbc.max.dx = Inf;
    cbc = cbc.LoosenHeight();
    for (int i = 0; i < n; i++) {
        auto& v = children[i];
        if (!v.layout || IsCollapsed(v.layout)) {
            v.size = {};
            continue;
        }
        v.size = v.layout->Layout(cbc);
    }

    int maxWidth = bc.HasBoundedWidth() ? bc.max.dx : Inf;
    PackRows(maxWidth);

    // flex extra width per row among that row's flex children
    if (bc.HasBoundedWidth()) {
        Constraints fbc = cbc;
        for (auto& row : rows) {
            int totalFlex = 0;
            for (int i = row.start; i < row.start + row.count; i++) {
                auto& v = children[i];
                if (v.layout && !IsCollapsed(v.layout) && v.flex > 0) {
                    totalFlex += v.flex;
                }
            }
            int extra = maxWidth - row.width;
            if (totalFlex <= 0 || extra <= 0) {
                continue;
            }
            for (int i = row.start; i < row.start + row.count; i++) {
                auto& v = children[i];
                if (!v.layout || IsCollapsed(v.layout) || v.flex <= 0) {
                    continue;
                }
                int old = v.size.dx;
                int nw = old + Scale(extra, v.flex, totalFlex);
                v.size = v.layout->Layout(fbc.TightenWidth(nw));
                row.width += v.size.dx - old;
                row.height = std::max(row.height, v.size.dy);
            }
        }
    }

    int width = 0;
    int height = 0;
    for (int i = 0; i < len(rows); i++) {
        width = std::max(width, rows[i].width);
        if (i > 0) {
            height += rowGap;
        }
        height += rows[i].height;
    }
    return bc.Constrain(Size{width, height});
}

int Wrap::MinIntrinsicWidth(int height) {
    int w = 0;
    for (auto& v : children) {
        if (v.layout && !IsCollapsed(v.layout)) {
            w = std::max(w, v.layout->MinIntrinsicWidth(height));
        }
    }
    return w;
}

// with a bounded width this is the wrapped height; unbounded is one row
int Wrap::MinIntrinsicHeight(int width) {
    int n = ChildrenCount();
    if (n == 0) {
        return 0;
    }
    if (width == Inf || width <= 0) {
        int h = 0;
        for (auto& v : children) {
            if (v.layout && !IsCollapsed(v.layout)) {
                h = std::max(h, v.layout->MinIntrinsicHeight(Inf));
            }
        }
        return h;
    }
    int x = 0;
    int rowH = 0;
    int total = 0;
    int rowCount = 0;
    bool have = false;
    for (int i = 0; i < n; i++) {
        auto& v = children[i];
        if (!v.layout || IsCollapsed(v.layout)) {
            continue;
        }
        int cw = v.layout->MinIntrinsicWidth(Inf);
        int ch = v.layout->MinIntrinsicHeight(width);
        int next = have ? (x + colGap + cw) : cw;
        if (have && next > width) {
            if (rowCount > 0) {
                total += rowGap;
            }
            total += rowH;
            rowCount++;
            x = 0;
            rowH = 0;
            have = false;
            next = cw;
        }
        x = next;
        rowH = std::max(rowH, ch);
        have = true;
    }
    if (have) {
        if (rowCount > 0) {
            total += rowGap;
        }
        total += rowH;
    }
    return total;
}

void Wrap::SetBounds(Rect bounds) {
    lastBounds = bounds;
    int y = bounds.y;
    for (int ri = 0; ri < len(rows); ri++) {
        auto& row = rows[ri];
        int inset = centerRows ? std::max(0, bounds.dx - row.width) / 2 : 0;
        int x = bounds.x + inset;
        if (rtl) {
            x = bounds.x + bounds.dx - inset;
        }
        for (int i = row.start; i < row.start + row.count; i++) {
            auto& v = children[i];
            if (!v.layout || IsCollapsed(v.layout)) {
                continue;
            }
            if (rtl) {
                x -= v.size.dx;
            }
            Rect cell{x, y, v.size.dx, row.height};
            v.layout->SetBounds(AlignInCell(cell, v.size, CrossAxisAlign::CrossStart, alignCross));
            if (rtl) {
                x -= colGap;
            } else {
                x += v.size.dx + colGap;
            }
        }
        y += row.height + rowGap;
    }
}

void LayoutAndSizeToContent(ILayout* layout, int minDx, int minDy, HWND hwnd) {
    DpiScope dpiScope(hwnd);
    if (gEnableDebugLayout) {
        dbglayout(fmt("\nLayoutAndSizeToContent() %d,%d\n", minDx, minDy));
    }

    Constraints c = ExpandInf();
    c.min = {minDx, minDy};
    auto size = layout->Layout(c);
    Point min{0, 0};
    Point max{size.dx, size.dy};
    Rect bounds{min, max};
    layout->SetBounds(bounds);
    HwndResizeClientSize(hwnd, size.dx, size.dy);
    HwndScheduleRepaint(hwnd);
}

static Kind kindHwndSlot = "hwnd-slot";

HwndSlot::HwndSlot(HWND hwndIn, int dxIn, int dyIn) {
    kind = kindHwndSlot;
    hwnd = hwndIn;
    dx = dxIn;
    dy = dyIn;
}

HwndSlot::~HwndSlot() {
    // does not own hwnd
}

Size HwndSlot::Layout(const Constraints bc) {
    return bc.Constrain({dx, dy});
}

int HwndSlot::MinIntrinsicHeight(int /*width*/) {
    return dy;
}

int HwndSlot::MinIntrinsicWidth(int /*height*/) {
    return dx;
}

// Move the HWND into bounds (batched when winPos is set). A null or collapsed
// slot still records lastBounds so callers can place a lazily-created window.
void HwndSlot::SetBounds(Rect bounds) {
    lastBounds = bounds;
    if (!hwnd || IsCollapsed(this)) {
        return;
    }
    if (mapRtlX) {
        HWND parent = GetParent(hwnd);
        bounds.x = HwndMapChildXForRtlParent(parent, bounds.x, bounds.dx);
    }
    // A no-op SetWindowPos still sends WM_WINDOWPOSCHANGED and the TOC tree
    // shimmers 1-2px. Window resize must not touch the sidebar when its
    // client rect did not change (width is independent of the frame).
    if (ChildPosWithinParent(hwnd) == bounds) {
        return;
    }
    if (winPos) {
        winPos->MoveWindow(hwnd, bounds);
        return;
    }
    HwndMoveWindow(hwnd, &bounds);
}

MinDxBox::MinDxBox(ILayout* c, int dxIn) {
    child = c;
    dx = dxIn;
}

MinDxBox::~MinDxBox() {
    delete child;
}

int MinDxBox::LayoutChildCount() {
    return child ? 1 : 0;
}

ILayout* MinDxBox::LayoutChildAt(int) {
    return child;
}

int MinDxBox::MinIntrinsicWidth(int height) {
    int cw = child ? child->MinIntrinsicWidth(height) : 0;
    return std::max(dx, cw);
}

int MinDxBox::MinIntrinsicHeight(int width) {
    return child ? child->MinIntrinsicHeight(width) : 0;
}

Size MinDxBox::Layout(const Constraints bc) {
    int minW = dx;
    if (bc.min.dx > minW) {
        minW = bc.min.dx;
    }
    if (bc.HasBoundedWidth() && bc.max.dx < minW) {
        minW = bc.max.dx;
    }
    Constraints cc = bc;
    cc.min.dx = minW;
    Size s = child ? child->Layout(cc) : Size{minW, 0};
    return bc.Constrain({std::max(minW, s.dx), s.dy});
}

void MinDxBox::SetBounds(Rect r) {
    lastBounds = r;
    if (child) {
        child->SetBounds(r);
    }
}
