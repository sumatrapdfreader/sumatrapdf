/* Copyright 2024 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "base/Win.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"

#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/GuiColors.h"
#include "gui/TabColors.h"
#include "gui/VirtCtrl.h"
#include "gui/win/TabsCtrl.h"

//--- Tabs
//
// TabsCtrl is a VirtCtrl hosted in its own child HWND so the frame can
// SetWindowPos it, and so the drag loop can capture the mouse and map to
// screen coordinates. Each tab is a TabCtrl child with a VirtCloseButton.

static Kind kindTabs = "tabs";
static Kind kindTabCtrl = "tabCtrl";
static Kind kindTabsPlus = "tabsPlus";
static Kind kindTabGroupHeader = "tabGroupHeader";

using Gdiplus::Bitmap;
using Gdiplus::CompositingQualityHighQuality;
using Gdiplus::Font;
using Gdiplus::Graphics;
using Gdiplus::SolidBrush;
using Gdiplus::StringAlignmentCenter;
using Gdiplus::StringFormat;
using Gdiplus::TextRenderingHintClearTypeGridFit;
using Gdiplus::UnitPixel;

static const WStr kTabsCtrlClassName = L"SumatraTabsCtrlClass";

// hwnd is kept LTR (like the canvas); UI direction comes from the parent frame
static bool IsTabsRtl(HWND hwnd) {
    HWND parent = GetParent(hwnd);
    return parent && HwndIsRtl(parent);
}

TabInfo::~TabInfo() {
    str::Free(text);
    str::Free(tooltip);
    str::Free(pageText);
}

TabGroupInfo::~TabGroupInfo() {
    str::Free(label);
}

constexpr int kGroupStripeDy = 3;

// the chip is as wide as its label, within limits; without one it's a dot
static int GroupHeaderDx(TabsCtrl* tabs, TabGroupInfo* g) {
    int minDx = DpiScale(20);
    PlatformFont* font = tabs->GetFont();
    if (!font) {
        return minDx;
    }
    Str txt = g->label;
    int dx = len(txt) > 0 ? PlatformFontMeasureText(font, txt).dx + DpiScale(18) : minDx;
    return limitValue(dx, minDx, DpiScale(160));
}

//--- TabCtrl: one tab

// paints the tab (background, title, dirty dot) and hosts its ✕. It doesn't own
// its TabInfo: the control's `tabs` does
struct TabCtrl : VirtCtrl {
    TabsCtrl* tabsCtrl = nullptr;
    TabInfo* ti = nullptr;
    VirtCloseButton* closeBtn = nullptr;
    Size idealSize;
    // the ✕ glyph itself, inside the close button's larger hit area
    Rect rClose;

    TabCtrl();
    ~TabCtrl() override = default;

    int Idx();
    bool IsSelected();
    bool IsUnderMouse();
    bool CloseVisible();
    Color BgColor();

    Size GetIdealSize() override;
    void SetBounds(Rect) override;
    void Paint(VirtPaintCtx&) override;
    void OnMouseDown(VirtMouseEvent*);
    void OnMouseUp(VirtMouseEvent*);
    void OnHoverChanged();
    void OnGetTooltip(VirtTooltipEvent*);
    void OnCloseClick(VirtMouseEvent* ev = nullptr);
};

TabCtrl::TabCtrl() {
    kind = kindTabCtrl;
    colorDefaults = gColsTab;
    nColors = kColTabCount;
    onMouseDown = MkMethod1<TabCtrl, VirtMouseEvent*, &TabCtrl::OnMouseDown>(this);
    onMouseUp = MkMethod1<TabCtrl, VirtMouseEvent*, &TabCtrl::OnMouseUp>(this);
    onMouseEnter = MkMethod0<TabCtrl, &TabCtrl::OnHoverChanged>(this);
    onMouseLeave = MkMethod0<TabCtrl, &TabCtrl::OnHoverChanged>(this);
    onGetTooltip = MkMethod1<TabCtrl, VirtTooltipEvent*, &TabCtrl::OnGetTooltip>(this);
    closeBtn = new VirtCloseButton();
    closeBtn->onClick = MkMethod1<TabCtrl, VirtMouseEvent*, &TabCtrl::OnCloseClick>(this);
    closeBtn->visibility = Visibility::Collapse;
    AddChild(closeBtn);
}

int TabCtrl::Idx() {
    return tabsCtrl ? VecFind(tabsCtrl->tabs, ti) : -1;
}

bool TabCtrl::IsSelected() {
    int idx = Idx();
    if (idx < 0) {
        return false;
    }
    TabsCtrl* tc = tabsCtrl;
    if (tc->IsValidIdx(tc->tabForceShowSelected)) {
        return idx == tc->tabForceShowSelected;
    }
    return idx == tc->selectedIdx;
}

bool TabCtrl::IsUnderMouse() {
    return tabsCtrl && tabsCtrl->tabHighlighted == Idx();
}

Color TabCtrl::BgColor() {
    Color selected = GetColor(kColTabBg);
    Color inactive = GetColor(kColTabInactiveBg);
    bool isSelected = IsSelected();
    bool isUnderMouse = IsUnderMouse();
    // a tab with a color of its own keeps it, shaded when it isn't selected
    if (!IsSpecialColor(ti->tabColor)) {
        if (isSelected) {
            return ti->tabColor;
        }
        return AccentColor(ti->tabColor, isUnderMouse ? 35 : 25);
    }
    if (isSelected) {
        return selected;
    }
    return isUnderMouse ? AccentColor(inactive, 10) : inactive;
}

Size TabCtrl::GetIdealSize() {
    return idealSize;
}

// Close glyph grows with tab height (taller UI fonts / tab bar) so it
// stays usable on touch; floor 16 DIP, cap 28 DIP (issue #5220).
static int CloseGlyphDx(int tabDy) {
    int closeDy = limitValue(tabDy - DpiScale(6), DpiScale(16), DpiScale(28));
    return std::min(closeDy, tabDy);
}

// Padding between circle and tab edge; grow with the button.
static int CloseGlyphPad(int closeDx) {
    return std::max(DpiScale(6), closeDx / 2);
}

// what the ✕ takes from a tab sized to its label: the glyph, its padding and
// the gap before the label
static int CloseRoomDx(int tabDy) {
    int closeDx = CloseGlyphDx(tabDy);
    return closeDx + CloseGlyphPad(closeDx) + DpiScale(4);
}

// the ✕ is inset from the tab's edge, but its hit area is the whole gutter
// (~40 DIP, full height) so it stays easy to hit
void TabCtrl::SetBounds(Rect r) {
    VirtCtrl::SetBounds(r);
    HWND hwnd = GetHwnd();
    int dx = r.dx;
    int dy = r.dy;

    int closeDx = CloseGlyphDx(dy);
    int closeDy = closeDx;
    int closePad = CloseGlyphPad(closeDx);
    // Keep the glyph inside the tab when tabs are very narrow.
    if (closeDx + closePad > dx && dx > 0) {
        closeDx = std::min(closeDx, std::max(DpiScale(12), dx - 2));
        closeDy = closeDx;
        closePad = std::max(1, (dx - closeDx) / 2);
    }
    int closeY = (dy - closeDy) / 2;

    // Hit target: at least ~40 DIP wide (touch-friendly), full tab height.
    // Cap at half the tab so title still has a drag/select zone.
    int minHitDx = DpiScale(40);
    int hitDx = std::max(closeDx + (2 * closePad), minHitDx);
    hitDx = std::min(hitDx, std::max(closeDx + closePad, dx / 2));
    hitDx = std::min(hitDx, dx);

    bool isRtl = IsTabsRtl(hwnd);
    Rect hit;
    if (isRtl) {
        hit = {r.x, r.y, hitDx, dy};
        rClose = {r.x + closePad, r.y + closeY, closeDx, closeDy};
    } else {
        hit = {r.x + dx - hitDx, r.y, hitDx, dy};
        rClose = {r.x + dx - closeDx - closePad, r.y + closeY, closeDx, closeDy};
    }
    // the glyph is painted in the button's content rect, so the padding is what
    // makes the hit area bigger than the ✕ itself
    closeBtn->padding.left = rClose.x - hit.x;
    closeBtn->padding.top = rClose.y - hit.y;
    closeBtn->padding.right = hit.Right() - rClose.Right();
    closeBtn->padding.bottom = hit.Bottom() - rClose.Bottom();
    closeBtn->SetBounds(hit);
}

// like Chrome: only the selected tab shows (and hit-tests) its ✕, so a click
// on a non-selected tab always selects it and can't accidentally close it.
// The pinned Home tab has no room for one
bool TabCtrl::CloseVisible() {
    bool hasRoom = !ti->fitToLabel || !ti->isPinned;
    return ti->canClose && hasRoom && IsSelected();
}

// how far below the middle of its line box a font's capitals sit: vertically
// centered text looks low next to a glyph centered on the same rect (the ✕).
// Fonts are interned, so the last one asked about is remembered
static int CapsBelowCenter(PlatformFont* font) {
    static PlatformFont* lastFont = nullptr;
    static int lastDy = 0;
    if (!font || font == lastFont) {
        return font ? lastDy : 0;
    }
    lastFont = font;
    lastDy = 0;
    HFONT hf = font->GetHFont();
    HDC hdc = GetDC(nullptr);
    if (!hdc) {
        return lastDy;
    }
    HGDIOBJ prev = SelectObject(hdc, hf);
    OUTLINETEXTMETRICW otm{};
    otm.otmSize = sizeof(otm);
    if (hf && GetOutlineTextMetricsW(hdc, sizeof(otm), &otm) && otm.otmsCapEmHeight > 0) {
        const TEXTMETRICW& tm = otm.otmTextMetrics;
        // twice the distances, to round once
        int capsMid2 = (2 * tm.tmAscent) - (int)otm.otmsCapEmHeight;
        lastDy = (capsMid2 - tm.tmHeight + 1) / 2;
    }
    SelectObject(hdc, prev);
    ReleaseDC(nullptr, hdc);
    return lastDy;
}

void TabCtrl::Paint(VirtPaintCtx& ctx) {
    Gfx* gfx = ctx.gfx;
    HWND hwnd = GetHwnd();
    Rect r = ctx.bounds;
    Color tabBgCol = BgColor();
    Color textColor = TabTextColorForBackground(GetColor(kColTabText), tabBgCol);
    if (ti->isError) {
        // a tab whose document failed to load shows its title in red, shaded
        // to stay readable on light and dark tab backgrounds
        textColor = IsLightColor(tabBgCol) ? MkRgb(0xC4, 0x1E, 0x1E) : MkRgb(0xFF, 0x6A, 0x6A);
    } else if (tabsCtrl->tabCornerRadius > 0 && !IsSelected() && !HasFlag(vwfHovered)) {
        // dimmed text on inactive tabs
        textColor = BlendOver(textColor, tabBgCol, IsLightColor(tabBgCol) ? 0x9e : 0xc5);
    }

    int radius = std::min(tabsCtrl->tabCornerRadius, r.dy / 2);
    if (radius > 0) {
        // the bar shows around the rounded top corners; tabs that look like
        // the bar (inactive, not hovered) are just the bar
        Color barBg = tabsCtrl->backdropKey != kColorUnset ? tabsCtrl->backdropKey : GetColor(kColTabBg);
        gfx->FillRect(r, barBg);
        Color edge = tabsCtrl->edgeColor;
        if (IsSelected() && edge != kColorUnset && r.dx > 2) {
            // outlined: the tab's shape in the edge color, then 1px in from the
            // sides and the top in the tab's. Open at the bottom, where
            // PaintEdges() runs the line on along the bar
            gfx->FillRoundedRect({r.x, r.y, r.dx, 2 * radius}, radius, edge);
            gfx->FillRect({r.x, r.y + radius, r.dx, r.dy - radius}, edge);
            int inR = std::max(radius - 1, 1);
            gfx->FillRoundedRect({r.x + 1, r.y + 1, r.dx - 2, 2 * inR}, inR, tabBgCol);
            gfx->FillRect({r.x + 1, r.y + 1 + inR, r.dx - 2, r.dy - 1 - inR}, tabBgCol);
        } else if (tabBgCol != barBg) {
            // a rounded rect for the top, a plain one for the rest: square at
            // the bottom, where the tab meets the toolbar
            Rect top = {r.x, r.y, r.dx, 2 * radius};
            gfx->FillRoundedRect(top, radius, tabBgCol);
            gfx->FillRect({r.x, r.y + radius, r.dx, r.dy - radius}, tabBgCol);
        }
    } else {
        gfx->FillRect(r, tabBgCol);
    }

    bool isRtl = IsTabsRtl(hwnd);
    PlatformFont* font = tabsCtrl->GetFont();

    // a tab in a group wears the group's color as a stripe along its bottom
    TabGroupInfo* group = tabsCtrl->FindGroup(ti->groupId);
    if (group) {
        int stripe = DpiScale(kGroupStripeDy);
        gfx->FillRect({r.x, r.Bottom() - stripe, r.dx, stripe}, group->color);
    }

    // draw text — inset from the close glyph (size varies with tab height),
    // or using the full tab width when the ✕ is hidden
    Rect rTxt = r;
    int textPad = DpiScale(8);
    int textGap = DpiScale(4);
    bool closeVisible = CloseVisible();
    if (isRtl) {
        // RTL: close on the left — text after the close circle
        int textLeft = closeVisible ? rClose.x + rClose.dx + textGap : r.x + textPad;
        rTxt.x = textLeft;
        rTxt.dx = std::max(0, (r.x + r.dx - textPad) - textLeft);
    } else {
        // LTR: close on the right — text before the close circle
        rTxt.x = r.x + textPad;
        int textRight = closeVisible ? rClose.x - textGap : r.x + r.dx - textPad;
        rTxt.dx = std::max(0, textRight - rTxt.x);
    }
    PlatformFont* pageFont = font;
    int pageDx = 0;
    if (len(ti->pageText) > 0) {
        PlatformFont* scaled = GetScaledPlatformFont(font, 85);
        if (scaled) {
            pageFont = scaled;
        }
        pageDx = gfx->MeasureText(ti->pageText, pageFont).dx;
        if (pageDx + DpiScale(12) >= rTxt.dx) {
            pageDx = 0;
        }
    }

    Rect rFile = rTxt;
    Rect rPage{};
    if (pageDx > 0) {
        if (isRtl) {
            rPage = {rTxt.x, rTxt.y, pageDx, rTxt.dy};
            rFile.x = rTxt.x + pageDx;
            rFile.dx = rTxt.dx - pageDx;
        } else {
            rFile.dx = rTxt.dx - pageDx;
            rPage = {rFile.Right(), rTxt.y, pageDx, rTxt.dy};
        }
    }

    u32 fmt = gfxTextEllipsis | gfxTextVCenter | (isRtl ? gfxTextRight : gfxTextLeft);
    if (ti->fitToLabel) {
        // the margins are the tab's own: see FitToLabelDx(). The label keeps its
        // place whether the ✕ shows or not
        rFile = r;
        if (!ti->isPinned) {
            int room = CloseRoomDx(r.dy);
            rFile.dx = std::max(0, rFile.dx - room);
            if (isRtl) {
                rFile.x += room;
            }
        }
        fmt = gfxTextEllipsis | gfxTextVCenter | gfxTextCenter;
    }
    if (radius > 0) {
        // Windows 11: the title's capitals on the ✕'s center line
        int up = std::max(0, CapsBelowCenter(font));
        rFile.y -= up;
        rPage.y -= up;
    }
    gfx->DrawText(ti->text, rFile, fmt, font, textColor);
    if (pageDx > 0) {
        Color pageCol = AccentColor(textColor, 40);
        u32 pageFmt = gfxTextVCenter | gfxTextNoClip | (isRtl ? gfxTextRight : gfxTextLeft);
        gfx->DrawText(ti->pageText, rPage, pageFmt, pageFont, pageCol);
    }

    // draw red dot after tab text for dirty (unsaved) tabs
    if (ti->isDirty) {
        int dotRadius = DpiScale(3);
        // the text may have been ellipsized, so the dot goes after whichever is
        // narrower: the text or the room it had
        int textDx = std::min(gfx->MeasureText(ti->text, font).dx, rFile.dx);
        int textEnd = isRtl ? rFile.Right() : rFile.x + textDx;
        int maxX = rFile.Right() - (dotRadius * 2);
        int dotX = std::min(textEnd + dotRadius, maxX);
        int dotY = r.y + ((r.dy - (dotRadius * 2)) / 2);
        gfx->FillEllipse({dotX, dotY, dotRadius * 2, dotRadius * 2}, MkRgb(0xEE, 0x22, 0x22));
    }

    // the ✕ blends into the tab, so it takes the tab's background
    closeBtn->SetColor(kColCloseCircle, tabBgCol);
}

void TabCtrl::OnMouseDown(VirtMouseEvent* ev) {
    tabsCtrl->OnTabMouseDown(this, *ev);
    ev->didHandle = true;
}

void TabCtrl::OnMouseUp(VirtMouseEvent* ev) {
    // the drag / migration handling needs capture and screen coordinates, so it
    // stays in the host WndProc
    ev->didHandle = true;
}

void TabCtrl::OnHoverChanged() {
    Invalidate();
    if (tabsCtrl && tabsCtrl->tabCornerRadius > 0) {
        // repaint neighbors so separators next to hovered tabs update cleanly
        int i = Idx();
        if (i > 0) {
            if (TabCtrl* prev = tabsCtrl->TabCtrlAt(i - 1)) {
                prev->Invalidate();
            }
        }
        if (i >= 0 && i + 1 < tabsCtrl->TabCount()) {
            if (TabCtrl* next = tabsCtrl->TabCtrlAt(i + 1)) {
                next->Invalidate();
            }
        }
    }
}

// VirtRoot::UpdateTooltip shows this. A second TTF_SUBCLASS tooltip on the
// tab HWND used to appear as well, so the tip showed twice.
void TabCtrl::OnGetTooltip(VirtTooltipEvent* ev) {
    if (!tabsCtrl || !tabsCtrl->withToolTips || !ti) {
        return;
    }
    ev->tip = str::DupTemp(ti->tooltip);
}

void TabCtrl::OnCloseClick(VirtMouseEvent*) {
    tabsCtrl->CloseTab(Idx());
}

//--- TabsPlusBtn: the "+" after the tabs

struct TabsPlusBtn : VirtCtrl {
    TabsCtrl* tabsCtrl = nullptr;

    TabsPlusBtn();
    ~TabsPlusBtn() override = default;

    Size GetIdealSize() override;
    void Paint(VirtPaintCtx&) override;
    void OnInvalidate();
    void OnClick(VirtMouseEvent*);
};

TabsPlusBtn::TabsPlusBtn() {
    kind = kindTabsPlus;
    colorDefaults = gColsTab;
    nColors = kColTabCount;
    cursor = CursorId::Hand;
    onMouseEnter = MkMethod0<TabsPlusBtn, &TabsPlusBtn::OnInvalidate>(this);
    onMouseLeave = MkMethod0<TabsPlusBtn, &TabsPlusBtn::OnInvalidate>(this);
    onClick = MkMethod1<TabsPlusBtn, VirtMouseEvent*, &TabsPlusBtn::OnClick>(this);
}

Size TabsPlusBtn::GetIdealSize() {
    return bounds.Size();
}

void TabsPlusBtn::Paint(VirtPaintCtx& ctx) {
    Gfx* gfx = ctx.gfx;
    Rect r = ctx.bounds;
    bool rounded = tabsCtrl->tabCornerRadius > 0;
    Color bgCol = GetColor(kColTabBg);
    bool isHovered = HasFlag(vwfHovered);
    bool isPressed = rounded && HasFlag(vwfPressed);
    if (isHovered || isPressed) {
        if (rounded) {
            Color base = GetColor(kColTabInactiveBg);
            bool light = IsLightColor(base);
            bgCol = BlendOver(light ? kColBlack : kColWhite, base,
                              isPressed ? (light ? 0x06 : 0x0a) : (light ? 0x09 : 0x0f));
            int inset = std::max(1, r.dy / 6);
            Rect sq = r;
            sq.Inflate(-inset, -inset);
            gfx->FillRoundedRect(sq, std::min(tabsCtrl->tabCornerRadius / 2, sq.dy / 2), bgCol);
        } else {
            bgCol = AccentColor(GetColor(kColTabInactiveBg), 10);
            gfx->FillRect(r, bgCol);
        }
    }
    Color col = TabTextColorForBackground(GetColor(kColTabText), bgCol);
    int cx = r.x + (r.dx / 2);
    int cy = r.y + (r.dy / 2);
    int arm = r.dy / 5;
    if (rounded) {
        // thin "+" matching windows 11 caption glyphs
        HWND hwnd = GetHwnd();
        int dpi = hwnd ? DpiGetForHwnd(hwnd) : DpiGet();
        int t = std::max(1, DpiScaleByDpi(dpi, 1));
        arm = DpiScaleByDpi(dpi, 5);
        gfx->FillRect({cx - arm, cy - (t / 2), (2 * arm) + 1, t}, col);
        gfx->FillRect({cx - (t / 2), cy - arm, t, (2 * arm) + 1}, col);
        return;
    }
    gfx->DrawLineAA({cx - arm, cy}, {cx + arm, cy}, col, 2.0f, 255);
    gfx->DrawLineAA({cx, cy - arm}, {cx, cy + arm}, col, 2.0f, 255);
}

void TabsPlusBtn::OnInvalidate() {
    Invalidate();
}

void TabsPlusBtn::OnClick(VirtMouseEvent*) {
    if (tabsCtrl->onPlusClick.IsValid()) {
        tabsCtrl->onPlusClick.Call();
    }
}

//--- TabGroupHeader: the colored chip in front of a group's tabs. Clicking it
// collapses / expands the group

struct TabGroupHeader : VirtCtrl {
    TabsCtrl* tabsCtrl = nullptr;
    int groupId = 0;

    TabGroupHeader();
    ~TabGroupHeader() override = default;

    Size GetIdealSize() override;
    void Paint(VirtPaintCtx&) override;
    void OnInvalidate();
    void OnClick(VirtMouseEvent*);
    void OnGetTooltip(VirtTooltipEvent*);
};

TabGroupHeader::TabGroupHeader() {
    kind = kindTabGroupHeader;
    colorDefaults = gColsTab;
    nColors = kColTabCount;
    cursor = CursorId::Hand;
    onMouseEnter = MkMethod0<TabGroupHeader, &TabGroupHeader::OnInvalidate>(this);
    onMouseLeave = MkMethod0<TabGroupHeader, &TabGroupHeader::OnInvalidate>(this);
    onClick = MkMethod1<TabGroupHeader, VirtMouseEvent*, &TabGroupHeader::OnClick>(this);
    onGetTooltip = MkMethod1<TabGroupHeader, VirtTooltipEvent*, &TabGroupHeader::OnGetTooltip>(this);
}

Size TabGroupHeader::GetIdealSize() {
    return bounds.Size();
}

void TabGroupHeader::OnInvalidate() {
    Invalidate();
}

void TabGroupHeader::OnClick(VirtMouseEvent* ev) {
    ev->didHandle = true;
    if (!tabsCtrl->onGroupClick.IsValid()) {
        return;
    }
    TabsCtrl::GroupClickEvent gev;
    gev.tabs = tabsCtrl;
    gev.groupId = groupId;
    // may rebuild the strip, deleting this chip: nothing after the call
    tabsCtrl->onGroupClick.Call(&gev);
}

void TabGroupHeader::OnGetTooltip(VirtTooltipEvent* ev) {
    TabGroupInfo* g = tabsCtrl ? tabsCtrl->FindGroup(groupId) : nullptr;
    if (!g || !tabsCtrl->withToolTips || len(g->label) == 0) {
        return;
    }
    ev->tip = str::DupTemp(g->label);
}

void TabGroupHeader::Paint(VirtPaintCtx& ctx) {
    TabGroupInfo* g = tabsCtrl->FindGroup(groupId);
    if (!g) {
        return;
    }
    Gfx* gfx = ctx.gfx;
    Rect r = ctx.bounds;

    int padX = DpiScale(2);
    int padY = DpiScale(4);
    Rect chip = {r.x + padX, r.y + padY, std::max(0, r.dx - (2 * padX)), std::max(0, r.dy - (2 * padY))};
    Color col = g->color;
    if (HasFlag(vwfHovered)) {
        col = AccentColor(col, 12);
    }
    if (tabsCtrl->tabCornerRadius > 0) {
        int dpi = GetHwnd() ? DpiGetForHwnd(GetHwnd()) : DpiGet();
        gfx->FillRoundedRect(chip, std::min(DpiScaleByDpi(dpi, 4), chip.dy / 2), col);
    } else {
        gfx->FillRect(chip, col);
    }

    Str txt = g->label;
    if (len(txt) == 0) {
        return;
    }
    Color txtCol = IsLightColor(col) ? MkRgb(0x20, 0x20, 0x20) : MkRgb(0xff, 0xff, 0xff);
    Rect rTxt = {chip.x + DpiScale(6), chip.y, std::max(0, chip.dx - DpiScale(12)), chip.dy};
    gfx->DrawText(txt, rTxt, gfxTextEllipsis | gfxTextVCenter | gfxTextCenter, tabsCtrl->GetFont(), txtCol);
}

//--- TabsCtrl host window

static LRESULT CALLBACK TabsCtrlWindowProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    TabsCtrl* tabs = (TabsCtrl*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        CREATESTRUCT* cs = (CREATESTRUCT*)lparam;
        tabs = (TabsCtrl*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)tabs);
        tabs->hwnd = hwnd;
    }
    if (tabs && tabs->hwnd == hwnd) {
        return tabs->WndProc(hwnd, msg, wparam, lparam);
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

static void RegisterTabsCtrlClass() {
    static ATOM atom = 0;
    if (atom) {
        return;
    }
    WNDCLASSEXW wcex = {};
    wcex.cbSize = sizeof(wcex);
    wcex.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wcex.lpfnWndProc = TabsCtrlWindowProc;
    wcex.hInstance = GetInstance();
    wcex.hCursor = GetCachedCursor(IDC_ARROW);
    wcex.lpszClassName = kTabsCtrlClassName.s;
    atom = RegisterClassExW(&wcex);
    ReportIf(!atom);
}

//--- TabsCtrl

TabsCtrl::TabsCtrl() {
    kind = kindTabs;
    colorDefaults = gColsTab;
    nColors = kColTabCount;
}

TabsCtrl::~TabsCtrl() {
    Destroy();
    DeleteVecMembers(tabs);
    DeleteVecMembers(groups);
    // TabCtrl children are owned via VirtCtrl::children
}

void TabsCtrl::Destroy() {
    if (hwnd) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        HwndDestroyWindowSafe(&hwnd);
    }
    if (vroot) {
        // tops do not own us; clear root pointer before deleting
        VecReset(vroot->tops);
        delete vroot;
        vroot = nullptr;
    }
    SetRoot(nullptr);
}

void TabsCtrl::ScheduleRepaint() {
    if (hwnd) {
        HwndScheduleRepaint(hwnd);
    }
}

bool TabsCtrl::IsValidIdx(int idx) {
    return idx >= 0 && idx < TabCount();
}

int TabsCtrl::TabCount() {
    return len(tabs);
}

TabCtrl* TabsCtrl::TabCtrlAt(int idx) {
    if (!IsValidIdx(idx)) {
        return nullptr;
    }
    return tabCtrls[idx];
}

PlatformFont* TabsCtrl::GetFont() const {
    return font;
}

void TabsCtrl::SetFont(PlatformFont* fontIn) {
    font = fontIn;
    if (hwnd) {
        HwndSetFont(hwnd, fontIn ? fontIn->GetHFont() : nullptr);
    }
    ScheduleRepaint();
}

void TabsCtrl::SetIsVisible(bool show) {
    VirtCtrl::SetIsVisible(show);
    if (!hwnd) {
        return;
    }
    HwndSetWindowStyle(hwnd, WS_VISIBLE, show);
}

bool TabsCtrl::IsVisible() const {
    return VirtCtrl::IsVisible();
}

// the tab wnds are rebuilt whenever the tab list changes: there are few of them
// and it keeps the tree and the list impossible to get out of step
void TabsCtrl::RebuildTabCtrls() {
    RemoveAllChildren(true);
    VecReset(tabCtrls);
    VecReset(headerCtrls);
    int n = TabCount();
    for (int i = 0; i < n; i++) {
        auto* w = new TabCtrl();
        w->tabsCtrl = this;
        w->ti = tabs[i];
        VecAppend(tabCtrls, w);
        AddChild(w);
    }
    for (TabGroupInfo* g : groups) {
        auto* h = new TabGroupHeader();
        h->tabsCtrl = this;
        h->groupId = g->id;
        VecAppend(headerCtrls, h);
        AddChild(h);
    }
    plusBtn = new TabsPlusBtn();
    plusBtn->tabsCtrl = this;
    AddChild(plusBtn);
}

// label plus 1rem (the font's size in pixels) on each side, and room for the
// ✕ unless it's the pinned Home tab (#6469)
static int FitToLabelDx(TabsCtrl* tabs, TabInfo* ti, int tabDy) {
    PlatformFont* font = tabs->GetFont();
    if (!font) {
        return tabs->tabDefaultDx;
    }
    constexpr float kPxPerPt = 96.f / 72.f;
    int rem = DpiScale((int)(font->GetSize() * kPxPerPt + 0.5f));
    int dx = PlatformFontMeasureText(font, ti->text).dx + (2 * rem);
    if (!ti->isPinned) {
        dx += CloseRoomDx(tabDy);
    }
    return dx;
}

// a document tab sized to its file name (TabsEqualWidth = false): the margins
// TabCtrl::Paint() uses, so the name isn't ellipsized. Room for the ✕ is kept
// when it's hidden, so selecting a tab doesn't resize it
static int FitToNameDx(TabsCtrl* tabs, TabInfo* ti, int tabDy) {
    PlatformFont* font = tabs->GetFont();
    if (!font) {
        return tabs->tabDefaultDx;
    }
    int dx = DpiScale(8) + PlatformFontMeasureText(font, ti->text).dx + 1;
    if (len(ti->pageText) > 0) {
        PlatformFont* pageFont = GetScaledPlatformFont(font, 85);
        dx += PlatformFontMeasureText(pageFont ? pageFont : font, ti->pageText).dx;
    }
    if (ti->isDirty) {
        dx += DpiScale(9); // the red dot
    }
    dx += CloseRoomDx(tabDy);
    return std::min(dx, tabs->tabDefaultDx);
}

int TabsCtrl::TabDx(int idx) {
    if (idx < 0 || idx >= len(tabCtrls)) {
        return 0;
    }
    return tabCtrls[idx]->idealSize.dx;
}

// Calculates the size of a tab and lays the children out.
//
// The strip is a row of cells: a group's chip comes before its first tab, the
// tabs of a collapsed group take no room.
//
//   [Home] [a.pdf] [ Work ][b.pdf][c.pdf] [ Misc (2) ] [d.pdf] [+]
//                    chip   members        collapsed
void TabsCtrl::LayoutTabs() {
    if (!hwnd || !vroot) {
        return;
    }
    Rect rect = HwndClientRect(hwnd);
    int dy = rect.dy;
    int nTabs = TabCount();
    if (nTabs == 0) {
        // Do not ScheduleRepaint here: an empty bar with a forced repaint can
        // re-enter layout/paint forever if something keeps calling LayoutTabs
        // (issue #5861). The parent hides the control when there are no tabs.
        return;
    }

    // a chip shows when its group has a tab in the strip
    int headersDx = 0;
    for (TabGroupHeader* h : headerCtrls) {
        h->visibility = Visibility::Collapse;
        h->SetBounds({0, 0, 0, 0});
        TabGroupInfo* g = FindGroup(h->groupId);
        if (g && GroupFirstIdx(g->id) >= 0) {
            headersDx += GroupHeaderDx(this, g);
        }
    }
    int nShown = 0;
    for (int i = 0; i < nTabs; i++) {
        if (!IsTabHidden(i)) {
            nShown++;
        }
    }

    // the "+" is square and always there. Fit-to-label tabs take what their label
    // needs, the others share the rest
    int plusDx = dy;
    int availDx = rect.dx - 5 - plusDx - headersDx;
    int restDx = availDx;
    int nRest = 0;
    for (int i = 0; i < nTabs; i++) {
        if (IsTabHidden(i)) {
            tabCtrls[i]->idealSize = {0, dy};
            continue;
        }
        if (!tabs[i]->fitToLabel) {
            nRest++;
            continue;
        }
        int fitDx = std::min(FitToLabelDx(this, tabs[i], dy), availDx / std::max(1, nShown));
        tabCtrls[i]->idealSize = {fitDx, dy};
        restDx -= fitDx;
    }
    // TabsEqualWidth = false: as wide as the name, shrunk like equal-width
    // tabs when they don't fit, but never wider than the name needs
    Vec<int> nameDx;
    if (!equalWidth) {
        for (int i = 0; i < nTabs; i++) {
            if (!tabs[i]->fitToLabel && !IsTabHidden(i)) {
                VecAppend(nameDx, FitToNameDx(this, tabs[i], dy));
            }
        }
    }
    int dx;
    if (tabWidthFrozen && frozenTabDx > 0) {
        dx = frozenTabDx;
    } else if (equalWidth) {
        dx = std::min(tabDefaultDx, nRest > 0 ? restDx / nRest : restDx);
    } else {
        dx = FairShareCap(nameDx, restDx);
    }
    tabSize = {dx, dy};

    int nameIdx = 0;
    for (int i = 0; i < nTabs; i++) {
        if (IsTabHidden(i) || tabs[i]->fitToLabel) {
            continue;
        }
        int tabDx = equalWidth ? dx : std::min(dx, nameDx[nameIdx++]);
        tabCtrls[i]->idealSize = {tabDx, dy};
    }

    // the cells in strip order, with their widths
    Vec<VirtCtrl*> cells;
    Vec<int> cellDx;
    int totalW = 0;
    for (int i = 0; i < nTabs; i++) {
        int groupId = tabs[i]->groupId;
        bool startsGroup = groupId != 0 && (i == 0 || tabs[i - 1]->groupId != groupId);
        TabGroupInfo* g = startsGroup ? FindGroup(groupId) : nullptr;
        for (TabGroupHeader* h : headerCtrls) {
            if (g && h->groupId == groupId) {
                h->visibility = Visibility::Visible;
                int hdx = GroupHeaderDx(this, g);
                VecAppend(cells, (VirtCtrl*)h);
                VecAppend(cellDx, hdx);
                totalW += hdx;
            }
        }
        bool hidden = IsTabHidden(i);
        tabCtrls[i]->visibility = hidden ? Visibility::Collapse : Visibility::Visible;
        int tdx = hidden ? 0 : tabCtrls[i]->idealSize.dx;
        VecAppend(cells, (VirtCtrl*)tabCtrls[i]);
        VecAppend(cellDx, tdx);
        totalW += tdx;
    }

    // pack tabs left-to-right (LTR) or right-aligned with reversed order (RTL)
    bool isRtl = IsTabsRtl(hwnd);
    int x = 0;
    if (isRtl && totalW + plusDx < rect.dx) {
        x = rect.dx - totalW - plusDx;
    }
    vroot->SetBounds(rect);
    VirtCtrl::SetBounds(rect);

    // RTL: the tabs run right to left, so what comes after them is on the left
    if (isRtl) {
        plusBtn->SetBounds({rect.x + x, rect.y, plusDx, dy});
        x += plusDx;
    }
    int nCells = len(cells);
    for (int i = 0; i < nCells; i++) {
        int idx = isRtl ? (nCells - 1 - i) : i;
        // absolute client coords; TabCtrl::SetBounds rebases via parent origin
        cells[idx]->SetBounds({rect.x + x, rect.y, cellDx[idx], dy});
        x += cellDx[idx];
    }
    if (!isRtl) {
        plusBtn->SetBounds({rect.x + x, rect.y, plusDx, dy});
    }
}

// Finds the index of the tab which contains the given point.
TabsCtrl::MouseState TabsCtrl::TabStateFromMousePosition(const Point& p) {
    TabsCtrl::MouseState res;
    if (p.x < 0 || p.y < 0 || !vroot) {
        return res;
    }
    Point ptLocal{0, 0};
    ILayout* el = ElementFromPoint(vroot, p, &ptLocal);
    VirtCtrl* hit = el ? el->AsVirtCtrl() : nullptr;
    // the only child of a tab is its ✕, so anything below a tab is the ✕
    bool overClose = hit && hit->parent && IsVirtCtrlOfKind(hit->parent, kindTabCtrl);
    TabCtrl* tab = nullptr;
    for (VirtCtrl* w = hit; w; w = w->parent) {
        if (IsVirtCtrlOfKind(w, kindTabCtrl)) {
            tab = (TabCtrl*)w;
            break;
        }
        if (IsVirtCtrlOfKind(w, kindTabGroupHeader)) {
            res.headerGroupId = ((TabGroupHeader*)w)->groupId;
            return res;
        }
    }
    if (!tab) {
        return res;
    }
    res.tabIdx = tab->Idx();
    res.tabInfo = tab->ti;
    res.overClose = overClose && tab->CloseVisible();
    Rect r = tab->BoundsInWindow();
    Rect rightHalf = r;
    int halfDx = r.dx / 2;
    rightHalf.x = r.x + halfDx;
    rightHalf.dx = r.dx - halfDx;
    res.inRightHalf = rightHalf.Contains(p);
    return res;
}

// which tab the mouse is on decides the highlight and which ✕ is shown
void TabsCtrl::UpdateHover(int tabUnderMouse) {
    bool changed = (tabHighlighted != tabUnderMouse);
    tabHighlighted = tabUnderMouse;
    int n = TabCount();
    for (int i = 0; i < n; i++) {
        TabCtrl* w = tabCtrls[i];
        auto vis = w->CloseVisible() ? Visibility::Visible : Visibility::Collapse;
        if (w->closeBtn->visibility != vis) {
            w->closeBtn->visibility = vis;
            changed = true;
        }
    }
    if (changed) {
        ScheduleRepaint();
    }
}

HBITMAP TabsCtrl::RenderForDragging(int idx) {
    TabInfo* ti = GetTab(idx);
    TabCtrl* tw = TabCtrlAt(idx);
    if (!ti || !tw) {
        return nullptr;
    }
    Rect r = tw->BoundsInWindow();
    if (r.IsEmpty()) {
        return nullptr;
    }
    Bitmap bitmap(r.dx, r.dy);
    Graphics* gfx = Graphics::FromImage(&bitmap);
    if (!gfx) {
        return nullptr;
    }
    // DrawString() on a bitmap does not work with CompositingModeSourceCopy - obscure bug.
    gfx->SetCompositingMode(Gdiplus::CompositingModeSourceOver);
    gfx->SetCompositingQuality(CompositingQualityHighQuality);
    gfx->SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
    gfx->SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    gfx->SetPageUnit(UnitPixel);

    StringFormat sfFile(StringFormat::GenericDefault());
    sfFile.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    sfFile.SetLineAlignment(StringAlignmentCenter);
    sfFile.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    StringFormat sfPage(StringFormat::GenericDefault());
    sfPage.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    sfPage.SetLineAlignment(StringAlignmentCenter);
    sfPage.SetTrimming(Gdiplus::StringTrimmingNone);

    // the drag image is the tab as it looks while selected
    Color bgCol = GetColor(kColTabBg);
    Color textCol = TabTextColorForBackground(GetColor(kColTabText), bgCol);

    SolidBrush br(GdiRgbFromColor(bgCol));
    Gdiplus::Rect gr(0, 0, r.dx, r.dy);
    gfx->FillRectangle(&br, gr);

    Gdiplus::Font* f = GetFont() ? GetFont()->GetGdiplusFont() : nullptr;
    bool ownedFont = false;
    if (!f && GetFont()) {
        HDC hdc = GetDC(hwnd);
        f = new Font(hdc, GetFont()->GetHFont());
        ReleaseDC(hwnd, hdc);
        ownedFont = true;
    }

    Gdiplus::RectF rTxt(0, 0, (float)r.dx, (float)r.dy);
    rTxt.X += 8;
    rTxt.Width -= (8 + 8);

    int pageDx = 0;
    if (len(ti->pageText) > 0 && GetFont()) {
        pageDx = PlatformFontMeasureText(GetFont(), ti->pageText).dx;
        if (pageDx + 12 >= (int)rTxt.Width) {
            pageDx = 0;
        }
    }
    Gdiplus::RectF rFile = rTxt;
    Gdiplus::RectF rPage = rTxt;
    if (pageDx > 0) {
        rFile.Width = rTxt.Width - (float)pageDx;
        rPage.X = rFile.X + rFile.Width;
        rPage.Width = (float)pageDx;
    }

    if (f) {
        br.SetColor(GdiRgbFromColor(textCol));
        WCHAR* ws = CWStrTemp(ti->text);
        gfx->DrawString(ws, -1, f, rFile, &sfFile, &br);
        if (pageDx > 0) {
            br.SetColor(GdiRgbFromColor(AccentColor(textCol, 40)));
            WCHAR* wsPage = CWStrTemp(ti->pageText);
            gfx->DrawString(wsPage, -1, f, rPage, &sfPage, &br);
        }
    }
    if (ownedFont) {
        delete f;
    }

    HBITMAP ret = nullptr;
    bitmap.GetHBITMAP(Gdiplus::Color(255, 255, 255), &ret);
    delete gfx;
    return ret;
}

// must be called after LayoutTabs()
static void TabsCtrlUpdateAfterChangingTabsCount(TabsCtrl* tabs) {
    HWND hwnd = tabs->hwnd;
    if (hwnd && GetCapture() == hwnd) {
        ReleaseCapture();
    }
    tabs->tabBeingClosed = -1;
    Point mousePos = HwndGetCursorPos(hwnd);
    auto tabState = tabs->TabStateFromMousePosition(mousePos);
    bool canClose = tabState.tabInfo && tabState.tabInfo->canClose;
    bool overClose = tabState.overClose && canClose;
    int tabUnderMouse = tabState.tabIdx;
    tabs->UpdateHover(tabUnderMouse);
    tabs->tabHighlightedClose = overClose ? tabUnderMouse : -1;
    if (tabs->draggingTab) {
        tabs->draggingTab = false;
        ImageList_EndDrag();
    }
}

static void TriggerSelectionChanged(TabsCtrl* tabs) {
    if (!tabs->onSelectionChanged.IsValid()) {
        return;
    }
    TabsCtrl::SelectionChangedEvent ev;
    ev.tabs = tabs;
    ev.tabIdx = tabs->selectedIdx;
    tabs->onSelectionChanged.Call(&ev);
}

static bool TriggerSelectionChanging(TabsCtrl* tabs, int idx) {
    if (!tabs->onSelectionChanging.IsValid()) {
        // allow changing
        return false;
    }

    TabsCtrl::SelectionChangingEvent ev;
    ev.tabs = tabs;
    ev.tabIdx = idx;
    tabs->onSelectionChanging.Call(&ev);
    return ev.preventChanging;
}

static void TriggerTabMigration(TabsCtrl* tabs, int tabIdx, Point p) {
    if (!tabs->onTabMigration.IsValid()) {
        return;
    }
    TabsCtrl::MigrationEvent ev;
    ev.tabs = tabs;
    ev.tabIdx = tabIdx;
    ev.releasePoint = p;
    tabs->onTabMigration.Call(&ev);
}

static void TriggerTabClosed(TabsCtrl* tabs, int tabIdx) {
    if ((tabIdx < 0) || !tabs->onTabClosed.IsValid()) {
        return;
    }
    TabsCtrl::ClosedEvent ev;
    ev.tabs = tabs;
    ev.tabIdx = tabIdx;
    tabs->onTabClosed.Call(&ev);
}

// the app moves the tab if it asked to; returns false if it didn't
static bool TriggerTabDragged(TabsCtrl* tabs, int tab1, int tab2, int groupId) {
    if (!tabs->onTabDragged.IsValid()) {
        return false;
    }
    TabsCtrl::DraggedEvent ev;
    ev.tabs = tabs;
    ev.tab1 = tab1;
    ev.tab2 = tab2;
    ev.groupId = groupId;
    tabs->onTabDragged.Call(&ev);
    return true;
}

static void UpdateAfterDrag(TabsCtrl* tabsCtrl, int tabIdxFrom, int tabIdxTo) {
    int nTabs = tabsCtrl->TabCount();
    bool badState =
        (tabIdxFrom == tabIdxTo) || (tabIdxFrom < 0) || (tabIdxTo < 0) || (tabIdxFrom >= nTabs) || (tabIdxTo > nTabs);
    if (badState) {
        logf("tabIdxFrom: %d, tabIdxTo: %d, nTabs: %d\n", tabIdxFrom, tabIdxTo, nTabs);
        ReportDebugIf(true);
        return;
    }

    auto&& tabs = tabsCtrl->tabs;
    TabInfo* moved = tabs[tabIdxFrom];
    VecRemoveAt(tabs, tabIdxFrom);
    if (tabIdxFrom < tabIdxTo) {
        // we moved from left to right e.g. from 1 to 3
        // after removing 1 we insert not at 3 but 2
        tabIdxTo -= 1;
    }
    VecInsertAt(tabs, tabIdxTo, moved);
    tabsCtrl->RebuildTabCtrls();
    tabsCtrl->SetSelected(tabIdxTo);
    tabsCtrl->LayoutTabs();
    TabsCtrlUpdateAfterChangingTabsCount(tabsCtrl);
}

// clicking a tab selects it (and arms a possible drag)
void TabsCtrl::OnTabMouseDown(TabCtrl* tab, VirtMouseEvent& ev) {
    int idx = tab->Idx();
    UpdateHover(idx);
    if (idx != selectedIdx) {
        if (TriggerSelectionChanging(this, idx)) {
            return;
        }
        SetSelected(idx);
        TriggerSelectionChanged(this);
        // LoadModelIntoTab() can pump messages; ensure tabs are fully painted.
        HwndRepaintNow(hwnd);
    }
    // SetSelected/TriggerSelectionChanged above can pump messages
    // (LoadModelIntoTab), which may remove or rebuild tabs and free `tab`
    TabInfo* ti = GetTab(idx);
    TabCtrl* curTab = TabCtrlAt(idx);
    if (!ti || !curTab || curTab->ti != ti || ti->isPinned) {
        return;
    }
    Rect r = curTab->BoundsInWindow();
    grabLocation.x = ev.ptWindow.x - r.x;
    grabLocation.y = ev.ptWindow.y - r.y;
    SetCapture(hwnd);
}

void TabsCtrl::CloseTab(int idx) {
    if (!IsValidIdx(idx)) {
        return;
    }
    // freeze tab widths so next close button stays under cursor;
    // unfreezes when mouse leaves the tab control
    frozenTabDx = tabSize.dx;
    tabWidthFrozen = true;
    HWND h = hwnd;
    LONG_PTR owner = (LONG_PTR)this;
    TriggerTabClosed(this, idx);
    // TriggerTabClosed() might have destroyed the window and this TabsCtrl
    if (GetWindowLongPtrW(h, GWLP_USERDATA) != owner) {
        return;
    }
    ScheduleRepaint();
    tabBeingClosed = -1;
}

void TabsCtrl::Paint(VirtPaintCtx&) {
    // children paint themselves; host WM_PAINT fills the background
}

void TabsCtrl::PaintEdges(Gfx* gfx) {
    Rect rc = HwndClientRect(hwnd);
    if (rc.IsEmpty()) {
        return;
    }
    int y = rc.Bottom() - 1;
    int idx = GetSelected();
    TabCtrl* sel = idx >= 0 ? TabCtrlAt(idx) : nullptr;
    Rect b = sel && sel->IsVisible() ? sel->BoundsInWindow() : Rect{};
    bool selVisible = !b.IsEmpty() && b.x < rc.Right() && b.Right() > rc.x;
    if (selVisible && b.Bottom() < rc.Bottom()) {
        // below the tab, if it stops short of the bottom: more of the tab, so it
        // still runs into the toolbar
        int gapDy = rc.Bottom() - b.Bottom();
        gfx->FillRect({b.x, b.Bottom(), b.dx, gapDy}, sel->BgColor());
        gfx->FillRect({b.x, b.Bottom(), 1, gapDy}, edgeColor);
        gfx->FillRect({b.Right() - 1, b.Bottom(), 1, gapDy}, edgeColor);
    }
    // 1px vertical divider between adjacent unselected, unhovered tabs on the same row
    int nTabs = TabCount();
    int dpi = DpiGetForHwnd(hwnd);
    int sepPad = DpiScaleByDpi(dpi, 8);
    bool rtl = IsTabsRtl(hwnd);
    for (int i = 0; i + 1 < nTabs; i++) {
        if (i == idx || i + 1 == idx) {
            continue;
        }
        TabCtrl* t1 = TabCtrlAt(i);
        TabCtrl* t2 = TabCtrlAt(i + 1);
        if (!t1 || !t2 || !t1->IsVisible() || !t2->IsVisible()) {
            continue;
        }
        if (t1->HasFlag(vwfHovered) || t2->HasFlag(vwfHovered)) {
            continue;
        }
        Rect b1 = t1->BoundsInWindow();
        Rect b2 = t2->BoundsInWindow();
        // skip across row breaks or intervening TabGroupHeader chips
        if (b1.y != b2.y) {
            continue;
        }
        bool adjacent = rtl ? (std::abs(b2.Right() - b1.x) <= 1) : (std::abs(b1.Right() - b2.x) <= 1);
        if (!adjacent) {
            continue;
        }
        int sepX = rtl ? b1.x : (b1.Right() - 1);
        int sepDy = b1.dy - (2 * sepPad);
        if (sepDy > 0 && sepX >= rc.x && sepX < rc.Right()) {
            gfx->FillRect({sepX, b1.y + sepPad, 1, sepDy}, edgeColor);
        }
    }
    if (!selVisible) {
        gfx->FillRect({rc.x, y, rc.dx, 1}, edgeColor);
        return;
    }
    // the bottom line meets the tab's sides
    if (b.x + 1 > rc.x) {
        gfx->FillRect({rc.x, y, b.x + 1 - rc.x, 1}, edgeColor);
    }
    if (rc.Right() > b.Right() - 1) {
        gfx->FillRect({b.Right() - 1, y, rc.Right() - (b.Right() - 1), 1}, edgeColor);
    }
}

LRESULT TabsCtrl::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_MOUSEACTIVATE) {
        HWND frame = GetAncestor(hwnd, GA_ROOT);
        if (frame && GetForegroundWindow() == frame) {
            return MA_NOACTIVATE;
        }
    }
    // a finger's: no tab tooltip pops up under it (VirtTreeOnMessage)
    if (IsTouchPointerMessage(msg, wp)) {
        LRESULT res = 0;
        VirtTreeOnMessage(hwnd, vroot, msg, wp, lp, res);
    }
    Point mousePos = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    if (WM_MOUSELEAVE == msg) {
        mousePos = HwndGetCursorPos(hwnd);
    }

    TabsCtrl::MouseState tabState;

    bool overClose = false;
    bool canClose = true;
    int tabUnderMouse = -1;

    if ((msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || (msg == WM_MOUSELEAVE)) {
        tabState = TabStateFromMousePosition(mousePos);
        tabUnderMouse = tabState.tabIdx;
        canClose = tabState.tabInfo && tabState.tabInfo->canClose;
        overClose = tabState.overClose && canClose;
        lastMousePos = mousePos;
    }

    if (draggingTab && msg == WM_MOUSEMOVE) {
        Point p = HwndMapWindowPoint(hwnd, nullptr, mousePos);
        ImageList_DragMove(p.x, p.y);
        return 0;
    }

    // Check if mouse has moved beyond system drag threshold
    bool beyondDragThreshold = false;
    if (msg == WM_MOUSEMOVE && GetCapture() == hwnd && !draggingTab) {
        TabCtrl* hlCtrl = TabCtrlAt(tabHighlighted);
        if (hlCtrl) {
            int cxDrag = GetSystemMetrics(SM_CXDRAG);
            int cyDrag = GetSystemMetrics(SM_CYDRAG);
            Rect r = hlCtrl->BoundsInWindow();
            beyondDragThreshold =
                (abs(mousePos.x - grabLocation.x - r.x) > cxDrag) || (abs(mousePos.y - grabLocation.y - r.y) > cyDrag);
        }
    }

    switch (msg) {
        case WM_NCHITTEST: {
            // parts that are HTTRANSPARENT are used to move the window
            if (!inTitleBar || hwnd == GetCapture()) {
                return HTCLIENT;
            }
            mousePos = HwndScreenToClient(hwnd, mousePos);
            tabState = TabStateFromMousePosition(mousePos);
            if (tabState.tabIdx >= 0 || tabState.headerGroupId != 0 ||
                (plusBtn && plusBtn->BoundsInWindow().Contains(mousePos))) {
                return HTCLIENT;
            }
            return HTTRANSPARENT;
        }

        case WM_SIZE:
            LayoutTabs();
            break;

        case WM_MOUSELEAVE: {
            if (tabWidthFrozen) {
                tabWidthFrozen = false;
                LayoutTabs();
            }
            LRESULT res = 0;
            if (vroot) {
                vroot->OnMessage(msg, wp, lp, res);
            }
            tabHighlightedClose = -1;
            UpdateHover(-1);
            break;
        }

        case WM_MOUSEMOVE: {
            TrackMouseLeave(hwnd);
            bool isDragging = (GetCapture() == hwnd);
            int hl = tabHighlighted;
            if (isDragging && beyondDragThreshold) {
                if (hl < 0) {
                    return 0;
                }
                // move the tab out: draw it as a image and drag around the screen
                TabCtrl* hlCtrl = TabCtrlAt(hl);
                HBITMAP hbmp = RenderForDragging(hl);
                if (!hbmp || !hlCtrl) {
                    logf("TabsCtrl::WndProc: RenderForDragging failed for tab %d\n", hl);
                    return 0;
                }
                // only now: WM_LBUTTONUP drops the tab while it's set
                draggingTab = true;
                Rect r = hlCtrl->BoundsInWindow();
                HIMAGELIST himl = ImageList_Create(r.dx, r.dy, 0, 1, 0);
                ImageList_Add(himl, hbmp, nullptr);
                ImageList_BeginDrag(himl, 0, grabLocation.x, grabLocation.y);
                DeleteObject(hbmp);
                ImageList_Destroy(himl);
                Point p = HwndMapWindowPoint(hwnd, nullptr, mousePos);
                ImageList_DragEnter(nullptr, p.x, p.y);
                return 0;
            }

            LRESULT res = 0;
            if (vroot) {
                vroot->OnMessage(msg, wp, lp, res);
            }

            if (hl != tabUnderMouse) {
                UpdateHover(tabUnderMouse);
                return 0;
            }
            int xHl = -1;
            if (overClose && !isDragging) {
                xHl = hl;
            }
            if (tabHighlightedClose != xHl) {
                tabHighlightedClose = xHl;
                ScheduleRepaint();
            }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            // a ✕ closes only when both press and release are on it
            tabBeingClosed = overClose ? tabUnderMouse : -1;
            LRESULT res = 0;
            if (vroot) {
                vroot->OnMessage(msg, wp, lp, res);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            // end the drag before ReleaseCapture() so WM_CAPTURECHANGED doesn't cancel it
            bool droppingTab = draggingTab;
            if (draggingTab) {
                draggingTab = false;
                ImageList_EndDrag();
            }
            bool isDragging = (GetCapture() == hwnd);
            if (isDragging) {
                ReleaseCapture();
            }
            if (tabBeingClosed != -1 && tabUnderMouse == tabBeingClosed && overClose) {
                // the ✕ is a control of its own: it runs CloseTab() from here
                LRESULT res = 0;
                if (vroot) {
                    vroot->OnMessage(msg, wp, lp, res);
                }
                return 0;
            }
            // we don't always get WM_MOUSEMOVE before WM_LBUTTONUP so
            // update the hover state
            UpdateHover(tabUnderMouse);

            if (!droppingTab) {
                LRESULT res = 0;
                if (vroot) {
                    vroot->OnMessage(msg, wp, lp, res);
                }
                return 0;
            }
            int selectedTab = selectedIdx;
            int dstIdx = -1;
            int dstGroupId = 0;
            TabGroupInfo* dropOnGroup = FindGroup(tabState.headerGroupId);
            if (dropOnGroup) {
                // dropped on a group's chip: it joins the group, at the front
                // (at the end of a collapsed one)
                dstGroupId = dropOnGroup->id;
                dstIdx = dropOnGroup->collapsed ? GroupLastIdx(dstGroupId) + 1 : GroupFirstIdx(dstGroupId);
            } else if (tabUnderMouse >= 0) {
                dstIdx = tabUnderMouse;
                if (tabState.inRightHalf) {
                    dstIdx++;
                }
                dstGroupId = tabState.tabInfo ? tabState.tabInfo->groupId : 0;
            } else {
                // migrate to new/different window
                Point scPoint = HwndClientToScreen(hwnd, mousePos);
                TriggerTabMigration(this, selectedTab, scPoint);
                return 0;
            }
            if (dstIdx < 0) {
                return 0;
            }
            if ((dstIdx < TabCount()) && GetTab(dstIdx)->isPinned) {
                return 0;
            }
            if (TriggerTabDragged(this, selectedTab, dstIdx, dstGroupId)) {
                return 0;
            }
            if (dstIdx != selectedTab) {
                UpdateAfterDrag(this, selectedTab, dstIdx);
            }
            ScheduleRepaint();
            return 0;
        }

        case WM_CAPTURECHANGED: {
            // capture lost mid-drag (Alt+Tab, a dialog): cancel it, or the next
            // button-up on the strip would drop the tab
            if (draggingTab) {
                draggingTab = false;
                ImageList_EndDrag();
            }
            break;
        }

        case WM_MBUTTONDOWN: {
            // middle-clicking unconditionally closes the tab
            tabBeingClosed = tabUnderMouse;
            if (tabBeingClosed < 0 || !canClose) {
                return 0;
            }
            CloseTab(tabBeingClosed);
            return 0;
        }

        case WM_RBUTTONUP:
        case WM_CONTEXTMENU: {
            LRESULT res = 0;
            if (VirtTreeOnMessage(hwnd, vroot, msg, wp, lp, res)) {
                return res;
            }
            break;
        }

        case WM_SETCURSOR: {
            LRESULT res = 0;
            if (VirtTreeOnMessage(hwnd, vroot, msg, wp, lp, res)) {
                return res;
            }
            break;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            // BeginPaint / EndPaint only to consume the update region: ValidateRect
            // doesn't clear it on a hidden control, so WM_PAINT was regenerated
            // forever (fullscreen hides the tab bar), starving the low-priority
            // WM_TIMER that drives smooth wheel scrolling (issue #5865).
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            defer {
                EndPaint(hwnd, &ps);
            };
            if (!IsWindowVisible(hwnd)) {
                return 0;
            }
            Rect clientRc = HwndClientRect(hwnd);
            if (clientRc.IsEmpty()) {
                return 0;
            }
            Color bgCol = GetColor(kColTabBg);
            bool backdrop = backdropKey != kColorUnset;
            if (backdrop) {
                bgCol = backdropKey;
            }
            if (vroot) {
                Func1<Gfx*> edges;
                if (tabCornerRadius > 0 && edgeColor != kColorUnset) {
                    edges = MkMethod1<TabsCtrl, Gfx*, &TabsCtrl::PaintEdges>(this);
                }
                PaintVirtTree(vroot, hdc, clientRc, bgCol, backdrop ? backdropKey : kColorUnset, edges);
            } else {
                // no tabs: nothing but the background (black is transparent
                // over a DWM backdrop)
                HdcFillRect(hdc, clientRc, backdrop ? (Color)0 : bgCol);
            }
            return 0;
        }

        case WM_NCDESTROY:
            // HWND is going away; detach without DestroyWindow
            if (this->hwnd == hwnd) {
                this->hwnd = nullptr;
            }
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            break;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

HWND TabsCtrl::Create(TabsCtrl::CreateArgs& args) {
    RegisterTabsCtrlClass();
    withToolTips = args.withToolTips;
    tabDefaultDx = args.tabDefaultDx;
    equalWidth = args.equalWidth;
    font = args.font;
    ctrlID = args.ctrlID;

    DWORD style = WS_CHILD | WS_CLIPSIBLINGS | WS_VISIBLE;
    DWORD exStyle = 0;
    if (args.isRtl) {
        exStyle |= WS_EX_LAYOUTRTL | WS_EX_NOINHERITLAYOUT;
    }

    HWND created = CreateWindowExW(exStyle, kTabsCtrlClassName.s, L"", style, 0, 0, 0, 0, args.parent,
                                   (HMENU)(INT_PTR)ctrlID, GetInstance(), this);
    ReportIf(!created || created != hwnd);
    if (!hwnd) {
        return nullptr;
    }
    if (font) {
        HwndSetFont(hwnd, font->GetHFont());
    }

    vroot = new VirtRoot(hwnd);
    // non-owning top: MainWindow owns TabsCtrl, TabsCtrl owns vroot
    Vec<VirtCtrl*> tops;
    VecAppend(tops, this);
    vroot->SetTops(tops);
    return hwnd;
}

Size TabsCtrl::GetIdealSize() {
    Size sz{32, 128};
    return sz;
}

// takes ownership of tab
int TabsCtrl::InsertTab(int idx, TabInfo* tab, bool update) {
    ReportIf(idx < 0);
    VecInsertAt(tabs, idx, tab);
    RebuildTabCtrls();
    if (update) {
        // LayoutTabs() must be before SetSelected() because SetSelected()
        // triggers sync repaint which paints tab texts in wrong positions
        // because we didn't position them yet in layout.
        LayoutTabs();
        SetSelected(idx);
        TabsCtrlUpdateAfterChangingTabsCount(this);
    }
    return idx;
}

void TabsCtrl::SetPageText(int idx, Str page) {
    TabInfo* tab = GetTab(idx);
    if (!tab) {
        return;
    }
    if (tab->pageText && page && str::Eq(tab->pageText, page)) {
        return;
    }
    str::ReplaceWithCopy(&tab->pageText, page);
    if (!equalWidth) {
        LayoutTabs();
    }
    ScheduleRepaint();
}

void TabsCtrl::SetTextAndTooltip(int idx, Str text, Str tooltip2) {
    TabInfo* tab = GetTab(idx);
    if (!tab) {
        return;
    }
    str::ReplaceWithCopy(&tab->text, text);
    str::ReplaceWithCopy(&tab->tooltip, tooltip2);
    LayoutTabs();
    // Immediate paint so F2 rename / path changes show without waiting for
    // hover or the next idle paint (tabs-in-titlebar caption especially).
    HwndRepaintNow(hwnd);
}

void TabsCtrl::SetTabDirty(int idx, bool dirty) {
    TabInfo* tab = GetTab(idx);
    if (tab && tab->isDirty != dirty) {
        tab->isDirty = dirty;
        LayoutTabs();
        // LayoutTabs only schedules a repaint; force it so the dirty (red dot)
        // indicator updates immediately (e.g. right after editing a form field)
        HwndRepaintNow(hwnd);
    }
}

// returns userData because it's not owned by TabsCtrl
UINT_PTR TabsCtrl::RemoveTab(int idx) {
    // GetTabIdx's "not found" is -1; a nested DDE CloseAllTabs / CloseWindow can
    // remove the tab before the outer CloseTab resumes. Do not index tabs[-1].
    if (idx < 0 || idx >= TabCount()) {
        if (idx < -1) {
            ReportIf(true);
        } else {
            logf("TabsCtrl::RemoveTab: out-of-range idx=%d (tabs=%d)\n", idx, TabCount());
        }
        return 0;
    }
    int selectedTab = selectedIdx;
    TabInfo* tab = tabs[idx];
    UINT_PTR userData = tab->userData;
    VecRemoveAt(tabs, idx);
    delete tab;
    RebuildTabCtrls();
    if (TabCount() > 0 && selectedTab >= 0) {
        if (idx < selectedTab) {
            selectedTab--;
        } else if (idx == selectedTab) {
            selectedTab = 0;
        }
        SetSelected(selectedTab);
    } else {
        selectedIdx = -1;
    }
    LayoutTabs();
    // the rebuilt tabs only show once painted; a close not from a tab's X (a
    // command, the context menu) has nothing else repaint the strip (#6469)
    if (TabCount() > 0) {
        ScheduleRepaint();
    }
    TabsCtrlUpdateAfterChangingTabsCount(this);
    return userData;
}

// Note: the caller should take care of deleting userData
void TabsCtrl::RemoveAllTabs() {
    DeleteVecMembers(tabs);
    VecReset(tabs);
    DeleteVecMembers(groups);
    VecReset(groups);
    selectedIdx = -1;
    RebuildTabCtrls();
    LayoutTabs();
    TabsCtrlUpdateAfterChangingTabsCount(this);
}

TabInfo* TabsCtrl::GetTab(int idx) {
    // This is the fail-safe accessor for tab indices that legitimately go out
    // of range: -1 ("no tab") and a stale index that can briefly occur during
    // teardown / DDE-triggered reload. Both are expected, so just bail to
    // nullptr (callers must null-check).
    if (idx < 0 || idx >= len(tabs)) {
        if (idx < -1) {
            // no sentinel ever produces an index below -1: treat as corruption
            ReportIf(true);
        } else if (idx != -1) {
            // idx >= tabs.Size() (idx >= 0): rare - a stale index during teardown
            // or a caller off-by-one. Log a breadcrumb so genuine caller bugs stay
            // diagnosable, without uploading a debug report. -1 ("no tab" sentinel)
            // is ubiquitous, so stay silent for it.
            logf("TabsCtrl::GetTab: out-of-range idx=%d (tabs=%d)\n", idx, len(tabs));
        }
        return nullptr;
    }
    return tabs[idx];
}

int TabsCtrl::GetSelected() {
    return selectedIdx;
}

int TabsCtrl::SetSelected(int idx) {
    int nTabs = TabCount();
    if (idx < 0 || idx >= nTabs) {
        logf("TabsCtrl::SetSelected(): idx: %d, TabsCount(): %d\n", idx, nTabs);
        ReportIf(true);
        return selectedIdx;
    }
    int prevSelectedIdx = selectedIdx;
    selectedIdx = idx;
    UpdateHover(tabHighlighted);
    HwndRepaintNow(hwnd);
    return prevSelectedIdx;
}

void TabsCtrl::SetHighlighted(int idx) {
    int oldSelectedIdx = selectedIdx;
    if (IsValidIdx(tabForceShowSelected)) {
        oldSelectedIdx = tabForceShowSelected;
    }
    int newSelectedIdx = selectedIdx;
    if (IsValidIdx(idx)) {
        newSelectedIdx = idx;
    }
    if (tabForceShowSelected == idx) {
        return;
    }
    tabForceShowSelected = idx;
    if (oldSelectedIdx == newSelectedIdx) {
        return;
    }
    UpdateHover(tabHighlighted);
    HwndRepaintNow(hwnd);
}

//--- tab groups

TabGroupInfo* TabsCtrl::FindGroup(int groupId) {
    if (groupId == 0) {
        return nullptr;
    }
    for (TabGroupInfo* g : groups) {
        if (g->id == groupId) {
            return g;
        }
    }
    return nullptr;
}

TabGroupInfo* TabsCtrl::GroupOfTab(int idx) {
    if (!IsValidIdx(idx)) {
        return nullptr;
    }
    return FindGroup(tabs[idx]->groupId);
}

int TabsCtrl::GroupFirstIdx(int groupId) {
    int n = TabCount();
    for (int i = 0; i < n; i++) {
        if (tabs[i]->groupId == groupId) {
            return i;
        }
    }
    return -1;
}

int TabsCtrl::GroupLastIdx(int groupId) {
    for (int i = TabCount() - 1; i >= 0; i--) {
        if (tabs[i]->groupId == groupId) {
            return i;
        }
    }
    return -1;
}

bool TabsCtrl::IsTabHidden(int idx) {
    TabGroupInfo* g = GroupOfTab(idx);
    return g && g->collapsed;
}

// the app sets new groups after this
void TabsCtrl::ClearGroups() {
    DeleteVecMembers(groups);
    VecReset(groups);
}
