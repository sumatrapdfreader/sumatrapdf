/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "gui/Dpi.h"
#include "base/Win.h"

#include "Theme.h"
#include "OverlayScrollbar.h"
#include "OverlayScrollbarCommon.h"

constexpr const WCHAR* kOverlayScrollbarClass = L"SUMATRA_OVERLAY_SCROLLBAR";

static bool gScrollbarClassRegistered = false;

// if true, draw small filled triangles instead of chevrons
static bool gThickArrows = true;

// all live overlay scrollbars, for global mouse tracking
static Vec<OverlayScrollbar*> gAllScrollbars;
static UINT_PTR gMouseTrackTimer = 0;
static Point gLastMousePos = {-1, -1};
static constexpr UINT_PTR kMouseTrackTimerID = 100;
static constexpr int kMouseTrackIntervalMs = 50;

// the names ng uses for these, so the code below is the same in both
bool IsAlwaysThickMode(OverlayScrollbar* sb) {
    return sb->mode == OverlayScrollbar::Mode::Thick;
}

Rect ClientRect(OverlayScrollbar* sb) {
    return HwndClientRect(sb->hwnd);
}

static void SendScrollMsg(OverlayScrollbar* sb, UINT scrollMsg, WPARAM wp) {
    SendMessageW(sb->hwndOwner, scrollMsg, wp, 0);
}

static UINT ScrollMsgForType(OverlayScrollbar* sb) {
    return IsVert(sb) ? WM_VSCROLL : WM_HSCROLL;
}

// The band the scrollbar occupies when thick, in screen coordinates. The mouse
// being in it is what turns a smart scrollbar thick, so it is always the thick
// width, whatever width the scrollbar is drawn at right now
static Rect GetScrollbarScreenRect(OverlayScrollbar* sb) {
    Rect ownerRc = HwndWindowRect(sb->hwndOwner);
    int scrollW = ScaledWidth(sb, true);
    if (IsVert(sb)) {
        return {ownerRc.x + ownerRc.dx - scrollW, ownerRc.y, scrollW, ownerRc.dy};
    }
    return {ownerRc.x, ownerRc.y + ownerRc.dy - scrollW, ownerRc.dx, scrollW};
}

// Check if hwnd is the same as or an ancestor of child
static bool IsOrIsParentOf(HWND hwnd, HWND child) {
    while (child) {
        if (child == hwnd) {
            return true;
        }
        child = GetParent(child);
    }
    return false;
}

// Sit just above the owner frame, so the bar is seen but doesn't cover the
// windows floating over the canvas (the annotation property row, the command
// palette). SetWindowPos inserts *after* the window it is given, so that is
// the one directly above the frame, not the frame itself (issue #6093).
static HWND ScrollbarZOrderAfter(OverlayScrollbar* sb) {
    HWND root = sb->hwndOwner ? GetAncestor(sb->hwndOwner, GA_ROOT) : nullptr;
    if (!root) {
        return HWND_TOP;
    }
    HWND above = GetWindow(root, GW_HWNDPREV);
    // skip ourselves: we are what is directly above the frame once shown
    while (above == sb->hwnd) {
        above = GetWindow(above, GW_HWNDPREV);
    }
    return above ? above : HWND_TOP;
}

static void ShowScrollbarHwnd(OverlayScrollbar* sb) {
    SetWindowPos(sb->hwnd, ScrollbarZOrderAfter(sb), 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);
}

// Cursor is over the owner canvas, not over another top-level window covering it
static bool MouseOverOwnerSurface(OverlayScrollbar* sb, Point pt) {
    Rect ownerRc = HwndWindowRect(sb->hwndOwner);
    if (!ownerRc.Contains(pt)) {
        return false;
    }
    POINT p{pt.x, pt.y};
    HWND hit = WindowFromPoint(p);
    if (!hit) {
        return false;
    }
    if (hit == sb->hwnd) {
        return true;
    }
    HWND ownerRoot = GetAncestor(sb->hwndOwner, GA_ROOT);
    HWND hitRoot = GetAncestor(hit, GA_ROOT);
    if (ownerRoot && hitRoot && hitRoot != ownerRoot) {
        return false;
    }
    return true;
}

// a capsule filling `r` (rounded ends along its long side), anti-aliased into
// premultiplied 32-bit pixels of a w x h bitmap
static void FillPill(DWORD* pixels, int w, int h, Rect r, Color col, u8 alpha) {
    if (r.dx <= 0 || r.dy <= 0) {
        return;
    }
    bool vert = r.dy >= r.dx;
    float rad = (float)(vert ? r.dx : r.dy) / 2.f;
    // the segment the capsule is drawn around
    float ax = (float)r.x + rad;
    float ay = (float)r.y + rad;
    float bx = vert ? ax : (float)r.Right() - rad;
    float by = vert ? (float)r.Bottom() - rad : ay;
    int x0 = std::max(r.x, 0);
    int y0 = std::max(r.y, 0);
    int x1 = std::min(r.Right(), w);
    int y1 = std::min(r.Bottom(), h);
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            float px = (float)x + 0.5f;
            float py = (float)y + 0.5f;
            // nearest point on the segment
            float qx = vert ? ax : std::clamp(px, ax, bx);
            float qy = vert ? std::clamp(py, ay, by) : ay;
            float d = sqrtf(((px - qx) * (px - qx)) + ((py - qy) * (py - qy)));
            float cover = std::clamp(rad - d + 0.5f, 0.f, 1.f);
            if (cover <= 0.f) {
                continue;
            }
            u8 sa = (u8)((float)alpha * cover + 0.5f);
            if (sa == 0) {
                continue;
            }
            DWORD src = PremultiplyPixel(col, sa);
            DWORD dst = pixels[(y * w) + x];
            if (sa == 255 || dst == 0) {
                pixels[(y * w) + x] = src;
            } else {
                // Porter-Duff src-over in premultiplied BGRA so anti-aliased
                // thumb edges blend smoothly over the thick track instead of
                // punching transparent fringes through it.
                u32 inv = 255 - sa;
                u32 da = (dst >> 24) & 0xff;
                u32 dr = (dst >> 16) & 0xff;
                u32 dg = (dst >> 8) & 0xff;
                u32 db = dst & 0xff;
                u32 oa = sa + (((da * inv) + 127) / 255);
                u32 or_ = ((src >> 16) & 0xff) + (((dr * inv) + 127) / 255);
                u32 og = ((src >> 8) & 0xff) + (((dg * inv) + 127) / 255);
                u32 ob = (src & 0xff) + (((db * inv) + 127) / 255);
                pixels[(y * w) + x] = (std::min(oa, 255u) << 24) | (std::min(or_, 255u) << 16) |
                                      (std::min(og, 255u) << 8) | std::min(ob, 255u);
            }
        }
    }
}

static DWORD ScalePremultPixel(DWORD px, float cover) {
    if (cover >= 1.f) {
        return px;
    }
    if (cover <= 0.f) {
        return 0;
    }
    u32 a = (u32)(((px >> 24) & 0xff) * cover + 0.5f);
    u32 r = (u32)(((px >> 16) & 0xff) * cover + 0.5f);
    u32 g = (u32)(((px >> 8) & 0xff) * cover + 0.5f);
    u32 b = (u32)((px & 0xff) * cover + 0.5f);
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static bool IsWin11OrLater() {
    static int cached = -1;
    if (cached < 0) {
        OSVERSIONINFOEX ver{};
        cached = (GetOsVersion(ver) &&
                  (ver.dwMajorVersion > 10 || (ver.dwMajorVersion == 10 && ver.dwBuildNumber >= kWin11Build)))
                     ? 1
                     : 0;
    }
    return cached != 0;
}

// Clip a layered overlay scrollbar where it overlaps a restored Win11 frame's
// DWM-rounded bottom corners so the popup never protrudes past the frame arc.
static void ClipScrollbarToFrameCorners(OverlayScrollbar* sb, DWORD* pixels, int w, int h, const Rect& wrc) {
    if (!IsWin11OrLater() || !sb->hwndOwner) {
        return;
    }
    HWND root = GetAncestor(sb->hwndOwner, GA_ROOT);
    if (!root || IsZoomed(root)) {
        return;
    }
    LONG_PTR style = GetWindowLongPtrW(root, GWL_STYLE);
    if (!(style & WS_THICKFRAME)) {
        return;
    }
    RECT rcClient{};
    if (!GetClientRect(root, &rcClient)) {
        return;
    }
    POINT ptTL{rcClient.left, rcClient.top};
    POINT ptBR{rcClient.right, rcClient.bottom};
    ClientToScreen(root, &ptTL);
    ClientToScreen(root, &ptBR);
    HMONITOR mon = MonitorFromWindow(root, MONITOR_DEFAULTTONEAREST);
    if (mon) {
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(mon, &mi) && ptTL.x <= mi.rcMonitor.left && ptTL.y <= mi.rcMonitor.top &&
            ptBR.x >= mi.rcMonitor.right && ptBR.y >= mi.rcMonitor.bottom) {
            return; // fullscreen: DWM corners are square
        }
    }
    int dpi = DpiGetForHwnd(root);
    float rad = (float)std::max(0, DpiScaleByDpi(dpi, 8) - 1);
    if (rad <= 0.f) {
        return;
    }
    // frame's visible edge sits 1px inside client rect (kFrameBorderSize)
    float frameL = (float)(ptTL.x + 1 - wrc.x);
    float frameR = (float)(ptBR.x - 1 - wrc.x);
    float frameB = (float)(ptBR.y - 1 - wrc.y);
    int rCeil = (int)ceilf(rad) + 2;

    auto clipCorner = [&](bool right) {
        float cx = right ? (frameR - rad) : (frameL + rad);
        float cy = frameB - rad;
        int x0 = std::max(0, right ? (int)floorf(cx) : 0);
        int x1 = std::min(w, right ? w : (int)ceilf(cx) + 1);
        int y0 = std::max(0, (int)floorf(cy));
        int y1 = std::min(h, (int)ceilf(frameB) + rCeil);
        if (right && (float)w <= cx) {
            return;
        }
        if (!right && 0.f >= cx) {
            return;
        }
        if ((float)h <= cy) {
            return;
        }
        for (int y = y0; y < y1; y++) {
            float py = (float)y + 0.5f;
            if (py <= cy) {
                continue;
            }
            for (int x = x0; x < x1; x++) {
                float px = (float)x + 0.5f;
                if (right ? (px <= cx) : (px >= cx)) {
                    continue;
                }
                float dx = px - cx;
                float dy = py - cy;
                float d = sqrtf((dx * dx) + (dy * dy));
                float cover = std::clamp(rad - d + 0.5f, 0.f, 1.f);
                pixels[(y * w) + x] = ScalePremultPixel(pixels[(y * w) + x], cover);
            }
        }
    };

    if (wrc.Right() > ptBR.x - rCeil && wrc.Bottom() > ptBR.y - rCeil) {
        clipCorner(true);
    }
    if (wrc.x < ptTL.x + rCeil && wrc.Bottom() > ptBR.y - rCeil) {
        clipCorner(false);
    }
}

// Update the layered window with the current appearance
static void PaintScrollbar(OverlayScrollbar* sb) {
    if (!sb->hwnd || !HwndIsVisible(sb->hwnd)) {
        return;
    }

    Rect wrc = HwndWindowRect(sb->hwnd);
    int w = wrc.dx;
    int h = wrc.dy;
    if (w <= 0 || h <= 0) {
        return;
    }

    HDC hdcScreen = GetDC(nullptr);
    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    if (!hdcMem) {
        ReleaseDC(nullptr, hdcScreen);
        return;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP hbmp = CreateDIBSection(hdcMem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hbmp || !bits) {
        if (hbmp) {
            DeleteObject(hbmp);
        }
        DeleteDC(hdcMem);
        ReleaseDC(nullptr, hdcScreen);
        return;
    }
    HBITMAP hbmpOld = (HBITMAP)SelectObject(hdcMem, hbmp);

    memset(bits, 0, (size_t)w * h * 4);

    bool thick = IsThick(sb);
    u8 alpha = kAlphaThin;
    if (thick) {
        // non-default themes define exact colors, so draw thick scrollbar fully opaque
        alpha = IsCurrentThemeDefault() ? kAlphaThick : 255;
    }

    auto fillRect = [&](Rect r, Color color) {
        DWORD pixel = PremultiplyPixel(color, alpha);
        DWORD* pixels = (DWORD*)bits;
        int x0 = std::max(r.x, 0);
        int y0 = std::max(r.y, 0);
        int x1 = std::min(r.x + r.dx, w);
        int y1 = std::min(r.y + r.dy, h);
        for (int y = y0; y < y1; y++) {
            for (int x = x0; x < x1; x++) {
                pixels[(y * w) + x] = pixel;
            }
        }
    };

    bool win11 = ThemeIsWin11();
    if (IsThick(sb)) {
        if (win11) {
            // straight-edged track flush with the window/toolbar; 1px inner border separates it from the page
            Color track = ThemeTrackColor();
            u8 prevAlpha = alpha;
            alpha = 255;
            fillRect(Rect(0, 0, w, h), track);
            Color stroke = Win11CardStrokeColor(track);
            if (IsVert(sb)) {
                fillRect(Rect(0, 0, 1, h), stroke);
            } else {
                fillRect(Rect(0, 0, w, 1), stroke);
            }
            alpha = prevAlpha;
        } else {
            fillRect(Rect(0, 0, w, h), ThemeTrackColor());
        }
    }

    Rect thumbRc = GetThumbRect(sb);
    Color thumbCol = sb->mouseOverThumb ? ThemeThumbHoverColor() : ThemeThumbColor();

    if (win11) {
        int dpi = DpiGetForHwnd(sb->hwndOwner ? sb->hwndOwner : sb->hwnd);
        if (IsThick(sb)) {
            int thumbW = std::min(DpiScaleByDpi(dpi, 6), IsVert(sb) ? thumbRc.dx : thumbRc.dy);
            if (IsVert(sb)) {
                thumbRc.x = (w - thumbW) / 2;
                thumbRc.dx = thumbW;
            } else {
                thumbRc.y = (h - thumbW) / 2;
                thumbRc.dy = thumbW;
            }
            FillPill((DWORD*)bits, w, h, thumbRc, thumbCol, 255);
        } else {
            int thinW = ScaledWidth(sb, false);
            int edgeOff = DpiScaleByDpi(dpi, 2);
            if (IsVert(sb)) {
                thumbRc.x = std::max(0, w - thinW - edgeOff);
                thumbRc.dx = thinW;
            } else {
                thumbRc.y = std::max(0, h - thinW - edgeOff);
                thumbRc.dy = thinW;
            }
            bool light = IsLightColor(ThemeTrackColor());
            // subtle opposite-luminance halo keeps the thin thumb legible over
            // pages whose brightness differs from the app theme (e.g. white PDF in dark mode)
            Rect halo = thumbRc;
            halo.Inflate(1, 1);
            halo = halo.Intersect(Rect(0, 0, w, h));
            FillPill((DWORD*)bits, w, h, halo, light ? kColWhite : kColBlack, 0x45);
            FillPill((DWORD*)bits, w, h, thumbRc, light ? kColBlack : kColWhite, light ? 0x72 : 0x8b);
        }
    } else {
        if (!IsThick(sb)) {
            int thinW = ScaledWidth(sb, false);
            if (IsVert(sb)) {
                thumbRc.x = (w - thinW) / 2;
                thumbRc.dx = thinW;
            } else {
                thumbRc.y = (h - thinW) / 2;
                thumbRc.dy = thinW;
            }
        }
        fillRect(thumbRc, thumbCol);
    }

    // find matches, over the thumb and opaque so they're seen on it
    Vec<Rect> markers;
    Rect currentMarker;
    GetFindMarkerRects(sb, markers, &currentMarker);
    if (len(markers) > 0 || !currentMarker.IsEmpty()) {
        u8 barAlpha = alpha;
        alpha = 255;
        for (Rect& r : markers) {
            fillRect(r, sb->findMarkerColor);
        }
        if (!currentMarker.IsEmpty()) {
            fillRect(currentMarker, sb->findMarkerCurrentColor);
        }
        alpha = barAlpha;
    }

    if (IsThick(sb)) {
        Gdiplus::Graphics gfx(hdcMem);
        gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

        Color arrowCol = ThemeThumbHoverColor();
        u8 ar = (u8)MulDiv(GetRValue(arrowCol), alpha, 255);
        u8 ag = (u8)MulDiv(GetGValue(arrowCol), alpha, 255);
        u8 ab = (u8)MulDiv(GetBValue(arrowCol), alpha, 255);
        Gdiplus::Color gdipArrowCol(alpha, ar, ag, ab);

        Rect arrowTop = GetArrowTopRect(sb);
        Rect arrowBot = GetArrowBottomRect(sb);

        if (gThickArrows) {
            // filled triangles (like Windows Terminal)
            Gdiplus::SolidBrush br(gdipArrowCol);
            // Windows 11 themes: WinUI's small solid carets
            float szDiv = ThemeIsWin11() ? 5.0f : 3.0f;
            if (IsVert(sb)) {
                float sz = (float)arrowTop.dx / szDiv;
                // up triangle
                float cx = (float)(arrowTop.x + (arrowTop.dx / 2));
                float cy = (float)(arrowTop.y + (arrowTop.dy / 2));
                Gdiplus::PointF upPts[3] = {
                    {cx, cy - (sz * 0.7f)},
                    {cx - sz, cy + (sz * 0.7f)},
                    {cx + sz, cy + (sz * 0.7f)},
                };
                gfx.FillPolygon(&br, upPts, 3);
                // down triangle
                cx = (float)(arrowBot.x + (arrowBot.dx / 2));
                cy = (float)(arrowBot.y + (arrowBot.dy / 2));
                Gdiplus::PointF downPts[3] = {
                    {cx - sz, cy - (sz * 0.7f)},
                    {cx + sz, cy - (sz * 0.7f)},
                    {cx, cy + (sz * 0.7f)},
                };
                gfx.FillPolygon(&br, downPts, 3);
            } else {
                float sz = (float)arrowTop.dy / szDiv;
                // left triangle
                float cx = (float)(arrowTop.x + (arrowTop.dx / 2));
                float cy = (float)(arrowTop.y + (arrowTop.dy / 2));
                Gdiplus::PointF leftPts[3] = {
                    {cx - (sz * 0.7f), cy},
                    {cx + (sz * 0.7f), cy - sz},
                    {cx + (sz * 0.7f), cy + sz},
                };
                gfx.FillPolygon(&br, leftPts, 3);
                // right triangle
                cx = (float)(arrowBot.x + (arrowBot.dx / 2));
                cy = (float)(arrowBot.y + (arrowBot.dy / 2));
                Gdiplus::PointF rightPts[3] = {
                    {cx - (sz * 0.7f), cy - sz},
                    {cx - (sz * 0.7f), cy + sz},
                    {cx + (sz * 0.7f), cy},
                };
                gfx.FillPolygon(&br, rightPts, 3);
            }
        } else {
            // chevron lines
            Gdiplus::Pen pen(gdipArrowCol, 1.5f);
            pen.SetStartCap(Gdiplus::LineCapRound);
            pen.SetEndCap(Gdiplus::LineCapRound);
            pen.SetLineJoin(Gdiplus::LineJoinRound);
            int inset = IsVert(sb) ? arrowTop.dx / 5 : arrowTop.dy / 5;

            if (IsVert(sb)) {
                int sz = arrowTop.dx / 5;
                float cx = (float)(arrowTop.x + (arrowTop.dx / 2));
                float cy = (float)(arrowTop.y + (arrowTop.dy / 2)) + ((float)inset / 2);
                Gdiplus::PointF upPts[3] = {
                    {cx - (float)sz, cy + ((float)sz / 2.0f)},
                    {cx, cy - ((float)sz / 2.0f)},
                    {cx + (float)sz, cy + ((float)sz / 2.0f)},
                };
                gfx.DrawLines(&pen, upPts, 3);

                cx = (float)(arrowBot.x + (arrowBot.dx / 2));
                cy = (float)(arrowBot.y + (arrowBot.dy / 2)) - ((float)inset / 2);
                Gdiplus::PointF downPts[3] = {
                    {cx - (float)sz, cy - ((float)sz / 2.0f)},
                    {cx, cy + ((float)sz / 2.0f)},
                    {cx + (float)sz, cy - ((float)sz / 2.0f)},
                };
                gfx.DrawLines(&pen, downPts, 3);
            } else {
                int sz = arrowTop.dy / 5;
                float cx = (float)(arrowTop.x + (arrowTop.dx / 2)) + ((float)inset / 2);
                float cy = (float)(arrowTop.y + (arrowTop.dy / 2));
                Gdiplus::PointF leftPts[3] = {
                    {cx + ((float)sz / 2.0f), cy - (float)sz},
                    {cx - ((float)sz / 2.0f), cy},
                    {cx + ((float)sz / 2.0f), cy + (float)sz},
                };
                gfx.DrawLines(&pen, leftPts, 3);

                cx = (float)(arrowBot.x + (arrowBot.dx / 2)) - ((float)inset / 2);
                cy = (float)(arrowBot.y + (arrowBot.dy / 2));
                Gdiplus::PointF rightPts[3] = {
                    {cx - ((float)sz / 2.0f), cy - (float)sz},
                    {cx + ((float)sz / 2.0f), cy},
                    {cx - ((float)sz / 2.0f), cy + (float)sz},
                };
                gfx.DrawLines(&pen, rightPts, 3);
            }
        }
    }

    GdiFlush();
    ClipScrollbarToFrameCorners(sb, (DWORD*)bits, w, h, wrc);

    POINT ptSrc = {0, 0};
    SIZE szWnd = {w, h};
    POINT ptDst = {wrc.x, wrc.y};
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(sb->hwnd, hdcScreen, &ptDst, &szWnd, hdcMem, &ptSrc, 0, &blend, ULW_ALPHA);

    SelectObject(hdcMem, hbmpOld);
    DeleteObject(hbmp);
    DeleteDC(hdcMem);
    ReleaseDC(nullptr, hdcScreen);
}

// Make the layered window fully transparent without hiding it.
// ShowWindow(SW_HIDE) can steal activation from other windows (e.g. command palette).
static void MakeLayeredWindowTransparent(HWND hwnd) {
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 0;
    blend.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(hwnd, nullptr, nullptr, nullptr, nullptr, nullptr, 0, &blend, ULW_ALPHA);
}

void SetState(OverlayScrollbar* sb, State newState) {
    if (sb->state == newState) {
        return;
    }
    bool wasVisible = IsVisible(sb);
    sb->state = newState;
    bool nowVisible = IsVisible(sb);

    OverlayScrollbarUpdatePos(sb);
    if (nowVisible) {
        if (!wasVisible) {
            ShowScrollbarHwnd(sb);
        }
        PaintScrollbar(sb);
    } else {
        // Make fully transparent instead of ShowWindow(SW_HIDE) because
        // SW_HIDE can trigger Z-order changes that hide other popups
        sb->mouseOverThumb = false;
        MakeLayeredWindowTransparent(sb->hwnd);
    }

    KillTimer(sb->hwnd, OverlayScrollbar::kTimerAutoHide);
    if (newState == State::SmartThin) {
        SetTimer(sb->hwnd, OverlayScrollbar::kTimerAutoHide, sb->showAfterScrollMs, nullptr);
    }
}

// Restart the thin-bar auto-hide countdown (showAfterScrollMs). SetState only
// arms the timer on a state transition, so continuous scroll while already
// SmartThin would otherwise let the earlier mouse-stop / first-reveal timer
// fire and hide the bar mid-scroll.
void RestartSmartThinAutoHide(OverlayScrollbar* sb) {
    if (!sb->hwnd || sb->state != State::SmartThin) {
        return;
    }
    KillTimer(sb->hwnd, OverlayScrollbar::kTimerAutoHide);
    SetTimer(sb->hwnd, OverlayScrollbar::kTimerAutoHide, sb->showAfterScrollMs, nullptr);
}

// ---- Global mouse tracking ----

static void CALLBACK MouseTrackTimerProc(HWND /*hwnd*/, UINT /*msg*/, UINT_PTR /*idEvent*/, DWORD /*time*/) {
    // e.g. splitter drag uses SetCapture(); don't react to cursor proximity then
    if (GetCapture()) {
        return;
    }

    Point pt = GetCursorPosition();

    bool mouseMoved = (pt.x != gLastMousePos.x || pt.y != gLastMousePos.y);
    gLastMousePos = pt;

    HWND hwndForeground = GetForegroundWindow();

    for (auto* sb : gAllScrollbars) {
        if (!sb->hwnd || !sb->hwndOwner) {
            continue;
        }

        if (!IsActive(sb)) {
            continue;
        }

        // Only process scrollbars whose owner is in the active window hierarchy
        bool ownerActive = IsOrIsParentOf(hwndForeground, sb->hwndOwner);
        if (!ownerActive) {
            // If we were showing, hide
            if (IsVisible(sb)) {
                if (!sb->isDragging) {
                    HideScrollbarWindow(sb, HideReason::Away);
                }
            }
            continue;
        }

        // Check if mouse is over the owner window's client area, and not over a
        // different top-level window covering it (edit annotations, etc.)
        bool overOwner = MouseOverOwnerSurface(sb, pt);

        // Is the mouse over the band the thick scrollbar occupies? Being merely
        // near it isn't enough: the thick bar used to pop out while the mouse
        // was still over the page, which is distracting while reading
        Rect sbRect = GetScrollbarScreenRect(sb);
        bool overScrollbar = sbRect.Contains(pt) && overOwner;

        if (sb->isDragging) {
            // Don't change state while dragging
            continue;
        }

        if (gOverlayScrollbarSuppressThick) {
            continue;
        }

        if (overScrollbar) {
            // Mouse is over the scrollbar area - show thick
            if (!IsThick(sb)) {
                ShowScrollbarWindow(sb, true);
            }
            // Update thumb hover state
            Point clientPt = HwndScreenToClient(sb->hwnd, pt);
            Rect thumbRc = GetThumbRect(sb);
            bool wasOver = sb->mouseOverThumb;
            sb->mouseOverThumb = thumbRc.Contains(clientPt);
            if (wasOver != sb->mouseOverThumb) {
                PaintScrollbar(sb);
            }
        } else if (overOwner && mouseMoved) {
            // Mouse is over owner and moving, but not over the scrollbar - show thin
            // IsThick() means transitioning from thick to thin
            if (IsThick(sb) || sb->state != State::SmartThin) {
                ShowScrollbarWindow(sb, false);
            }
            // Reset the auto-hide timer since mouse is moving
            KillTimer(sb->hwnd, OverlayScrollbar::kTimerAutoHide);
            SetTimer(sb->hwnd, OverlayScrollbar::kTimerAutoHide, sb->hideAfterMouseStopMs, nullptr);
        } else if (IsThick(sb) && !overOwner) {
            // Mouse left the owner area while thick - transition to hidden
            HideScrollbarWindow(sb, HideReason::Idle);
        }
        // If mouse is over owner but not moving, the existing auto-hide timer handles it
    }
}

static void StartMouseTracking() {
    if (gMouseTrackTimer) {
        return;
    }
    gLastMousePos = {-1, -1};
    gMouseTrackTimer = SetTimer(nullptr, kMouseTrackTimerID, kMouseTrackIntervalMs, MouseTrackTimerProc);
}

static void StopMouseTracking() {
    if (gMouseTrackTimer) {
        KillTimer(nullptr, gMouseTrackTimer);
        gMouseTrackTimer = 0;
    }
}

// ---- WndProc for scrollbar window (handles clicks, drag, wheel) ----

// the left button is up or the capture is gone: stop auto-repeat, finish a drag
static void EndScrollbarPress(OverlayScrollbar* sb) {
    if (sb->repeatScrollCode != 0) {
        sb->repeatScrollCode = 0;
        KillTimer(sb->hwnd, OverlayScrollbar::kTimerRepeatScroll);
    }
    if (sb->isDragging) {
        sb->isDragging = false;
        sb->nPos = sb->nTrackPos;
        PaintScrollbar(sb);
        SendScrollMsg(sb, ScrollMsgForType(sb), MAKEWPARAM(SB_THUMBPOSITION, sb->nPos));
    }
}

static LRESULT CALLBACK WndProcOverlayScrollbar(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    OverlayScrollbar* sb = (OverlayScrollbar*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!sb) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    switch (msg) {
        case WM_TIMER:
            if (wp == OverlayScrollbar::kTimerAutoHide) {
                if (!sb->isDragging) {
                    HideScrollbarWindow(sb, HideReason::Idle);
                }
                return 0;
            }
            if (wp == OverlayScrollbar::kTimerRepeatScroll) {
                if (sb->repeatScrollCode == 0) {
                    KillTimer(hwnd, OverlayScrollbar::kTimerRepeatScroll);
                    return 0;
                }
                SendScrollMsg(sb, ScrollMsgForType(sb), MAKEWPARAM(sb->repeatScrollCode, 0));
                if (sb->repeatIsInitial) {
                    // switch from initial delay to repeat rate
                    sb->repeatIsInitial = false;
                    UINT repeatMs = 0;
                    SystemParametersInfoW(SPI_GETKEYBOARDSPEED, 0, &repeatMs, 0);
                    // SPI_GETKEYBOARDSPEED returns 0-31, map to ~33-500ms (same as OS key repeat)
                    repeatMs = 400 - (repeatMs * 12);
                    SetTimer(hwnd, OverlayScrollbar::kTimerRepeatScroll, repeatMs, nullptr);
                }
                return 0;
            }
            break;

        case WM_MOUSEMOVE: {
            int mx = GET_X_LPARAM(lp);
            int my = GET_Y_LPARAM(lp);

            if (sb->isDragging) {
                int ptInTrack = IsVert(sb) ? my : mx;
                Rect track = GetTrackRect(sb);
                int range = sb->nMax - sb->nMin + 1;
                int trackLen = IsVert(sb) ? track.dy : track.dx;
                int thumbLen = ThumbLen(sb, trackLen);
                int scrollableTrack = trackLen - thumbLen;
                int scrollableRange = range - (int)sb->nPage;

                int dragDelta = ptInTrack - sb->dragStartY;
                int newPos = sb->dragStartPos;
                if (scrollableTrack > 0 && scrollableRange > 0) {
                    newPos = sb->dragStartPos + MulDiv(dragDelta, scrollableRange, scrollableTrack);
                }
                newPos = setMinMax(newPos, sb->nMin, sb->nMax - (int)sb->nPage + 1);
                sb->nTrackPos = newPos;
                PaintScrollbar(sb);
                SendScrollMsg(sb, ScrollMsgForType(sb), MAKEWPARAM(SB_THUMBTRACK, newPos));
                return 0;
            }

            // Thumb hover is handled by the global tracker, but also handle here
            // for responsiveness when already thick
            if (IsThick(sb)) {
                Rect thumbRc = GetThumbRect(sb);
                bool wasOver = sb->mouseOverThumb;
                sb->mouseOverThumb = thumbRc.Contains(Point(mx, my));
                if (wasOver != sb->mouseOverThumb) {
                    PaintScrollbar(sb);
                }
            }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            int mx = GET_X_LPARAM(lp);
            int my = GET_Y_LPARAM(lp);
            SetCapture(hwnd);

            if (IsThick(sb)) {
                Rect arrowTop = GetArrowTopRect(sb);
                Rect arrowBot = GetArrowBottomRect(sb);
                Point pt(mx, my);

                if (arrowTop.Contains(pt)) {
                    // SB_LINEUP == SB_LINELEFT, but spell out which axis we mean
                    UINT code = IsVert(sb) ? SB_LINEUP : SB_LINELEFT; // NOLINT(bugprone-branch-clone)
                    SendScrollMsg(sb, ScrollMsgForType(sb), MAKEWPARAM(code, 0));
                    sb->repeatScrollCode = code;
                    sb->repeatIsInitial = true;
                    UINT delayMs = 0;
                    SystemParametersInfoW(SPI_GETKEYBOARDDELAY, 0, &delayMs, 0);
                    delayMs = 250 + (delayMs * 250); // 0-3 maps to 250-1000ms
                    SetTimer(hwnd, OverlayScrollbar::kTimerRepeatScroll, delayMs, nullptr);
                    return 0;
                }
                if (arrowBot.Contains(pt)) {
                    // SB_LINEDOWN == SB_LINERIGHT, but spell out which axis we mean
                    UINT code = IsVert(sb) ? SB_LINEDOWN : SB_LINERIGHT; // NOLINT(bugprone-branch-clone)
                    SendScrollMsg(sb, ScrollMsgForType(sb), MAKEWPARAM(code, 0));
                    sb->repeatScrollCode = code;
                    sb->repeatIsInitial = true;
                    UINT delayMs = 0;
                    SystemParametersInfoW(SPI_GETKEYBOARDDELAY, 0, &delayMs, 0);
                    delayMs = 250 + (delayMs * 250);
                    SetTimer(hwnd, OverlayScrollbar::kTimerRepeatScroll, delayMs, nullptr);
                    return 0;
                }
            }

            // Shift+click: jump thumb center to click position
            if (GetKeyState(VK_SHIFT) & 0x8000) {
                int newPos = PosForThumbCenteredAt(sb, IsVert(sb) ? my : mx);
                sb->nTrackPos = newPos;
                PaintScrollbar(sb);
                SendScrollMsg(sb, ScrollMsgForType(sb), MAKEWPARAM(SB_THUMBTRACK, newPos));
                ReleaseCapture();
                return 0;
            }

            Rect thumbRc = GetThumbRect(sb);
            Point pt(mx, my);
            if (thumbRc.Contains(pt)) {
                sb->isDragging = true;
                sb->dragStartY = IsVert(sb) ? my : mx;
                sb->dragStartPos = sb->nPos;
                sb->nTrackPos = sb->nPos;
                return 0;
            }

            Rect track = GetTrackRect(sb);
            if (track.Contains(pt)) {
                int clickPos = IsVert(sb) ? my : mx;
                int thumbMid = IsVert(sb) ? (thumbRc.y + (thumbRc.dy / 2)) : (thumbRc.x + (thumbRc.dx / 2));
                UINT code;
                if (clickPos < thumbMid) {
                    // SB_PAGEUP == SB_PAGELEFT (same for DOWN/RIGHT); spell out the axis
                    code = IsVert(sb) ? SB_PAGEUP : SB_PAGELEFT; // NOLINT(bugprone-branch-clone)
                } else {
                    code = IsVert(sb) ? SB_PAGEDOWN : SB_PAGERIGHT; // NOLINT(bugprone-branch-clone)
                }
                SendScrollMsg(sb, ScrollMsgForType(sb), MAKEWPARAM(code, 0));
                sb->repeatScrollCode = code;
                sb->repeatIsInitial = true;
                UINT delayMs = 0;
                SystemParametersInfoW(SPI_GETKEYBOARDDELAY, 0, &delayMs, 0);
                delayMs = 250 + (delayMs * 250);
                SetTimer(hwnd, OverlayScrollbar::kTimerRepeatScroll, delayMs, nullptr);
                return 0;
            }
            ReleaseCapture();
            return 0;
        }

        case WM_LBUTTONUP:
            EndScrollbarPress(sb);
            ReleaseCapture();
            return 0;

        // capture taken away (Alt+Tab, a dialog) while an arrow or the thumb is
        // held: no button-up will come, so end the auto-repeat and the drag now
        case WM_CAPTURECHANGED:
            EndScrollbarPress(sb);
            return 0;

        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL:
            SendMessageW(sb->hwndOwner, msg, wp, lp);
            return 0;

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_NCHITTEST: {
            // pass through the rightmost 2px of a vertical scrollbar so the
            // frame can be resized there, but only when the canvas below passes
            // it on to the frame too. Maximized, that's the screen edge the
            // mouse is pushed against: the press would go to the canvas and
            // pan the page instead of grabbing the thumb (#6684).
            if (IsVert(sb)) {
                int x = GET_X_LPARAM(lp);
                Rect rc = HwndWindowRect(hwnd);
                if ((rc.x + rc.dx - x) <= 2 && SendMessageW(sb->hwndOwner, WM_NCHITTEST, 0, lp) == HTTRANSPARENT) {
                    return HTTRANSPARENT;
                }
            }
            LRESULT def = DefWindowProcW(hwnd, msg, wp, lp);
            if (def == HTNOWHERE) {
                return HTCLIENT;
            }
            return def;
        }
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void RegisterScrollbarClass() {
    if (gScrollbarClassRegistered) {
        return;
    }
    WNDCLASSEXW wcex{};
    wcex.cbSize = sizeof(wcex);
    wcex.style = CS_HREDRAW | CS_VREDRAW;
    wcex.lpfnWndProc = WndProcOverlayScrollbar;
    wcex.hInstance = GetModuleHandleW(nullptr);
    wcex.hCursor = GetCachedCursor(IDC_ARROW);
    wcex.lpszClassName = kOverlayScrollbarClass;
    RegisterClassExW(&wcex);
    gScrollbarClassRegistered = true;
}

OverlayScrollbar* OverlayScrollbarCreate(HWND hwndOwner, OverlayScrollbar::Type type, OverlayScrollbar::Mode mode) {
    RegisterScrollbarClass();

    auto* sb = new OverlayScrollbar();
    sb->hwndOwner = hwndOwner;
    sb->type = type;
    sb->mode = mode;
    sb->thinWidth = DpiScale(4);
    sb->thickWidth = DpiScale(16);
    int sysWidth = DpiGetSystemMetrics(IsVert(sb) ? SM_CXVSCROLL : SM_CYHSCROLL);
    if (sysWidth > 0) {
        sb->thickWidth = sysWidth;
    }
    DWORD exStyle = WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
    DWORD style = WS_POPUP;

    // use the top-level ancestor as owner so the scrollbar stays above its
    // own window but doesn't cover other application windows
    HWND hwndTopLevel = GetAncestor(hwndOwner, GA_ROOT);
    sb->hwnd = CreateWindowExW(exStyle, kOverlayScrollbarClass, nullptr, style, 0, 0, 1, 1, hwndTopLevel, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
    SetWindowLongPtrW(sb->hwnd, GWLP_USERDATA, (LONG_PTR)sb);

    // Register for global mouse tracking
    VecAppend(gAllScrollbars, sb);
    StartMouseTracking();

    return sb;
}

void OverlayScrollbarDestroy(OverlayScrollbar* sb) {
    if (!sb) {
        return;
    }

    // Unregister from global mouse tracking
    VecRemove(gAllScrollbars, sb);
    if (len(gAllScrollbars) == 0) {
        StopMouseTracking();
    }

    if (sb->hwnd) {
        KillTimer(sb->hwnd, OverlayScrollbar::kTimerAutoHide);
        DestroyWindow(sb->hwnd);
    }
    delete sb;
}

// Same API as SetScrollInfo / GetScrollInfo
void OverlayScrollbarSetInfo(OverlayScrollbar* sb, const SCROLLINFO* si, bool redraw) {
    if (!sb) {
        return;
    }
    bool changed = false;
    if (si->fMask & SIF_RANGE) {
        if (sb->nMin != si->nMin || sb->nMax != si->nMax) {
            changed = true;
        }
        sb->nMin = si->nMin;
        sb->nMax = si->nMax;
    }
    if (si->fMask & SIF_PAGE) {
        if (sb->nPage != si->nPage) {
            changed = true;
        }
        sb->nPage = si->nPage;
    }
    if (si->fMask & SIF_POS) {
        if (sb->nPos != si->nPos) {
            changed = true;
        }
        sb->nPos = si->nPos;
    }

    if (redraw && changed) {
        // Scroll moved: re-reveal the thin smart bar if auto-hidden, repaint the
        // thumb, and keep the auto-hide timer alive while scrolling continues
        // (wheel / keyboard / smooth-scroll ticks — not only mouse motion).
        if (IsVisible(sb)) {
            PaintScrollbar(sb);
            if (sb->state == State::SmartThin) {
                RestartSmartThinAutoHide(sb);
            }
        } else {
            ShowScrollbarWindow(sb, false);
        }
    }
}

void OverlayScrollbarGetInfo(OverlayScrollbar* sb, SCROLLINFO* si) {
    if (!sb) {
        return;
    }
    if (si->fMask & SIF_RANGE) {
        si->nMin = sb->nMin;
        si->nMax = sb->nMax;
    }
    if (si->fMask & SIF_PAGE) {
        si->nPage = sb->nPage;
    }
    if (si->fMask & SIF_POS) {
        si->nPos = sb->nPos;
    }
    if (si->fMask & SIF_TRACKPOS) {
        si->nTrackPos = sb->nTrackPos;
    }
}

// Call when owner window moves/resizes
void OverlayScrollbarUpdatePos(OverlayScrollbar* sb) {
    if (!sb || !sb->hwnd || !sb->hwndOwner) {
        return;
    }

    Rect ownerRc = HwndWindowRect(sb->hwndOwner);

    int scrollW = ScaledWidth(sb, IsThick(sb));
    int x, y, w, h;

    // Check if the sibling scrollbar (other orientation, same owner) is thick
    bool siblingThick = false;
    for (auto* other : gAllScrollbars) {
        if (other != sb && other->hwndOwner == sb->hwndOwner && IsThick(other)) {
            siblingThick = true;
            break;
        }
    }
    int siblingInset = 0;
    if (IsThick(sb) && siblingThick) {
        siblingInset = scrollW;
    }

    if (IsVert(sb)) {
        int inset = std::clamp(sb->topInset, 0, ownerRc.dy / 2);
        x = ownerRc.x + ownerRc.dx - scrollW;
        y = ownerRc.y + inset;
        w = scrollW;
        h = ownerRc.dy - siblingInset - inset;
    } else {
        x = ownerRc.x;
        y = ownerRc.y + ownerRc.dy - scrollW;
        w = ownerRc.dx - siblingInset;
        h = scrollW;
    }

    LONG_PTR exStyle = GetWindowLongPtrW(sb->hwnd, GWL_EXSTYLE);
    if (IsVisible(sb)) {
        exStyle &= ~WS_EX_TRANSPARENT;
    } else {
        exStyle |= WS_EX_TRANSPARENT;
    }
    SetWindowLongPtrW(sb->hwnd, GWL_EXSTYLE, exStyle);

    // SWP_NOOWNERZORDER: raising an owned popup otherwise raises the owner
    // frame over other top-level windows (command palette, annotations).
    UINT swpFlags = SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    HWND insertAfter = nullptr;
    // re-show the window if the state says it should be visible
    // (RelayoutFrame hides overlay scrollbar windows with SW_HIDE
    // to prevent them from appearing at stale positions)
    if (IsVisible(sb) && !HwndIsVisible(sb->hwnd)) {
        swpFlags |= SWP_SHOWWINDOW;
        insertAfter = ScrollbarZOrderAfter(sb);
    } else {
        swpFlags |= SWP_NOZORDER;
    }
    SetWindowPos(sb->hwnd, insertAfter, x, y, w, h, swpFlags);
}

// start a vertical bar below what covers the top of its owner
void OverlayScrollbarSetTopInset(OverlayScrollbar* sb, int inset) {
    if (!sb || sb->topInset == inset) {
        return;
    }
    sb->topInset = inset;
    OverlayScrollbarUpdatePos(sb);
}

// Hide the scrollbar window without stealing activation from other windows.
// Uses SWP_HIDEWINDOW | SWP_NOACTIVATE instead of ShowWindow(SW_HIDE).
void OverlayScrollbarHide(OverlayScrollbar* sb) {
    if (!sb || !sb->hwnd) {
        return;
    }
    SetWindowPos(sb->hwnd, nullptr, 0, 0, 0, 0,
                 SWP_HIDEWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
}

// the search's matches on a vertical bar (see SetFindMarkers)
void OverlayScrollbarSetFindMarkers(OverlayScrollbar* sb, const Vec<float>& markers, float current, Color col,
                                    Color currentCol) {
    if (sb && SetFindMarkers(sb, markers, current, col, currentCol)) {
        PaintScrollbar(sb);
    }
}

// Show/hide
void OverlayScrollbarShow(OverlayScrollbar* sb, bool show) {
    if (!sb) {
        return;
    }
    if (!show) {
        if (!IsActive(sb)) {
            return;
        }
        SetState(sb, State::Hidden);
        return;
    }

    // Already painted thin/thick — nothing to do. SmartInvisible still has an
    // IsWindowVisible layered HWND (fully transparent), so do not treat that as
    // shown: keyboard scroll / UpdateScrollbars must re-reveal it (#5850).
    if (IsVisible(sb) && HwndIsVisible(sb->hwnd)) {
        return;
    }
    if (!IsActive(sb) || sb->state == State::SmartInvisible) {
        ShowScrollbarWindow(sb, false);
        return;
    }
    // re-show if window was temporarily hidden (e.g. during relayout)
    OverlayScrollbarUpdatePos(sb);
    ShowScrollbarHwnd(sb);
    PaintScrollbar(sb);
}
