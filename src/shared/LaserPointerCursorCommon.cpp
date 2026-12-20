/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"

#include "LaserPointerCursor.h"

// Open palm for panning. Match the black outline and white fill of dragcursor.cur.
void OpenHandCursorPixels(u32* pixels, int size) {
    static const char* rows[] = {
        "       ##",          //
        "    ## #o# ##",      //
        "   #oo##o##oo#",     //
        "   #oo##o##oo# ##",  //
        "    #oo#o#oo# #oo#", //
        "    #oo#o#oo##oo#",  //
        " ## #ooooooo#oo#",   //
        "#oo##oooooooooo#",   //
        "#ooooooooooooo#",    //
        " #oooooooooooo#",    //
        "  #oooooooooo#",     //
        "   #ooooooooo#",     //
        "    #ooooooo#",      //
        "     #oooooo#",      //
        "     #oooooo#",      //
        "     ########",      //
    };
    float scale = 32.f / (float)size;
    for (int y = 0; y < size; y++) {
        int sy = (int)((y + 0.5f) * scale) - 8;
        const char* row = sy >= 0 && sy < (int)dimof(rows) ? rows[sy] : "";
        int n = (int)strlen(row);
        for (int x = 0; x < size; x++) {
            int sx = (int)((x + 0.5f) * scale) - 7;
            char c = sx >= 0 && sx < n ? row[sx] : ' ';
            pixels[y * size + x] = c == '#' ? 0xff000000 : c == 'o' ? 0xffffffff : 0;
        }
    }
}

// A laser dot: a white-hot center inside a saturated red core, surrounded by a
// glow that fades to transparent so the dot is visible on light and dark pages
// alike. Writes size*size premultiplied 0xAARRGGBB pixels, top row first.
void LaserPointerDotPixels(u32* pixels, int size) {
    float center = (float)size / 2.f;
    float glowR = center;
    float coreR = (float)size * 0.16f;
    float hotR = (float)size * 0.07f;
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            float dx = ((float)x + 0.5f) - center;
            float dy = ((float)y + 0.5f) - center;
            float d = sqrtf((dx * dx) + (dy * dy));

            // the glow, densest where it meets the core and quadratically
            // fading out; it also fills the core, so that anti-aliasing the
            // core's edge blends it into the glow rather than into a gap
            float t = limitValue((d - coreR) / (glowR - coreR), 0.f, 1.f);
            float glowA = (d < glowR) ? 0.45f * (1.f - t) * (1.f - t) : 0.f;
            // the dot itself, white-hot in the middle, saturated red at the edge
            float coreA = limitValue(coreR + 0.5f - d, 0.f, 1.f);
            float hot = limitValue(d / hotR, 0.f, 1.f);
            float coreG = 255.f - (200.f * hot);

            // core over glow, written out premultiplied (as 32bpp cursors want)
            float glowW = glowA * (1.f - coreA);
            float alpha = coreA + glowW;
            if (alpha <= 0.f) {
                pixels[(y * size) + x] = 0;
                continue;
            }
            u8 a = (u8)(alpha * 255.f);
            u8 r = (u8)((255.f * coreA) + (255.f * glowW));
            u8 g = (u8)((coreG * coreA) + (16.f * glowW));
            u8 b = g;
            pixels[(y * size) + x] = ((u32)a << 24) | ((u32)r << 16) | ((u32)g << 8) | b;
        }
    }
}

// --- the magnifier (MouseMode zoom) ---

// in units of the cursor's size
constexpr float kMagLensX = 0.38f;
constexpr float kMagLensY = 0.38f;
constexpr float kMagLensR = 0.25f;
constexpr float kMagRingDx = 0.065f;
constexpr float kMagHandleEnd = 0.86f;
constexpr float kMagHandleHalfDx = 0.065f;
constexpr float kMagPlusArm = 0.12f;
constexpr float kMagPlusHalfDx = 0.03f;
// the white edge around the black shape, so it shows on dark pages too
constexpr float kMagOutline = 0.035f;

static float DistToSegment(float px, float py, float ax, float ay, float bx, float by) {
    float vx = bx - ax;
    float vy = by - ay;
    float t = limitValue((((px - ax) * vx) + ((py - ay) * vy)) / ((vx * vx) + (vy * vy)), 0.f, 1.f);
    float dx = px - (ax + (t * vx));
    float dy = py - (ay + (t * vy));
    return sqrtf((dx * dx) + (dy * dy));
}

Point MagnifierCursorHotSpot(int size) {
    return Point((int)(kMagLensX * (float)size), (int)(kMagLensY * (float)size));
}

// Black ring, handle and plus with a white outline; the lens is see-through.
// Each shape is a signed distance (negative inside), so the edges come out
// anti-aliased at any size. Writes size*size premultiplied 0xAARRGGBB pixels,
// top row first.
void MagnifierCursorPixels(u32* pixels, int size) {
    float s = (float)size;
    float cx = kMagLensX * s;
    float cy = kMagLensY * s;
    float r = kMagLensR * s;
    float ringHalf = kMagRingDx * s / 2.f;
    // the handle starts on the outside of the ring, at 45 degrees
    float hStart = r + ringHalf;
    float hx = cx + (hStart * 0.7071f);
    float hy = cy + (hStart * 0.7071f);
    float hEnd = kMagHandleEnd * s;
    float handleHalf = kMagHandleHalfDx * s;
    float arm = kMagPlusArm * s;
    float plusHalf = kMagPlusHalfDx * s;
    float outline = kMagOutline * s;
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            float px = (float)x + 0.5f;
            float py = (float)y + 0.5f;
            float dx = px - cx;
            float dy = py - cy;
            float ring = fabsf(sqrtf((dx * dx) + (dy * dy)) - r) - ringHalf;
            float handle = DistToSegment(px, py, hx, hy, hEnd, hEnd) - handleHalf;
            float plusH = std::max(fabsf(dx) - arm, fabsf(dy) - plusHalf);
            float plusV = std::max(fabsf(dx) - plusHalf, fabsf(dy) - arm);
            float d = std::min(std::min(ring, handle), std::min(plusH, plusV));
            float black = limitValue(0.5f - d, 0.f, 1.f);
            float white = limitValue(0.5f - (d - outline), 0.f, 1.f);
            // black over white, premultiplied
            float alpha = black + (white * (1.f - black));
            if (alpha <= 0.f) {
                pixels[(y * size) + x] = 0;
                continue;
            }
            u8 a = (u8)(alpha * 255.f);
            u8 v = (u8)(255.f * white * (1.f - black));
            pixels[(y * size) + x] = ((u32)a << 24) | ((u32)v << 16) | ((u32)v << 8) | v;
        }
    }
}

// --- the laser trail ---

void LaserTrailClear(LaserTrail& t) {
    VecClear(t.points);
    VecClear(t.strokeCounts);
    VecClear(t.strokeEnds);
    t.drawing = false;
}

bool LaserTrailIsEmpty(const LaserTrail& t) {
    return len(t.strokeCounts) == 0;
}

bool LaserTrailSyncView(LaserTrail& t, const void* tab, int pageNo, Rect viewPort, float zoom, int rotation) {
    bool same =
        t.tab == tab && t.pageNo == pageNo && t.viewPort == viewPort && t.zoom == zoom && t.rotation == rotation;
    t.tab = tab;
    t.pageNo = pageNo;
    t.viewPort = viewPort;
    t.zoom = zoom;
    t.rotation = rotation;
    if (same || LaserTrailIsEmpty(t)) {
        return false;
    }
    LaserTrailClear(t);
    return true;
}

void LaserTrailBeginStroke(LaserTrail& t, Point to) {
    VecAppend(t.points, t.downPt);
    VecAppend(t.points, to);
    VecAppend(t.strokeCounts, 2);
    VecAppend(t.strokeEnds, (u64)0);
    t.drawing = true;
}

bool LaserTrailAddPoint(LaserTrail& t, Point pt) {
    if (!t.drawing || len(t.points) == 0 || VecLast(t.points) == pt) {
        return false;
    }
    VecAppend(t.points, pt);
    VecLast(t.strokeCounts)++;
    return true;
}

void LaserTrailEndStroke(LaserTrail& t, u64 now) {
    if (t.drawing && len(t.strokeEnds) > 0) {
        // 0 means "still drawing", so a stroke can't end at tick 0
        VecLast(t.strokeEnds) = now ? now : 1;
    }
    t.drawing = false;
}

u8 LaserTrailStrokeAlpha(const LaserTrail& t, int stroke, u64 now) {
    u64 ended = t.strokeEnds[stroke];
    if (ended == 0 || now <= ended + kLaserTrailHoldMs) {
        return 255;
    }
    u64 fading = now - ended - kLaserTrailHoldMs;
    if (fading >= (u64)kLaserTrailFadeMs) {
        return 0;
    }
    return (u8)(255 - (fading * 255 / kLaserTrailFadeMs));
}

bool LaserTrailExpire(LaserTrail& t, u64 now) {
    // strokes end in the order they were drawn, so the gone ones come first
    int nGone = 0;
    int nGonePoints = 0;
    while (nGone < len(t.strokeCounts) && t.strokeEnds[nGone] != 0 && LaserTrailStrokeAlpha(t, nGone, now) == 0) {
        nGonePoints += t.strokeCounts[nGone];
        nGone++;
    }
    if (nGone > 0) {
        VecRemoveAtN(t.points, 0, nGonePoints);
        VecRemoveAtN(t.strokeCounts, 0, nGone);
        VecRemoveAtN(t.strokeEnds, 0, nGone);
    }
    // a stroke still being drawn repaints as it grows, not on a timer
    for (u64 ended : t.strokeEnds) {
        if (ended != 0) {
            return true;
        }
    }
    return false;
}

Rect LaserTrailBounds(const LaserTrail& t, int pad) {
    if (len(t.points) == 0) {
        return {};
    }
    int x0 = t.points[0].x;
    int y0 = t.points[0].y;
    int x1 = x0;
    int y1 = y0;
    for (Point p : t.points) {
        x0 = std::min(x0, p.x);
        y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x);
        y1 = std::max(y1, p.y);
    }
    return Rect(x0 - pad, y0 - pad, x1 - x0 + (2 * pad) + 1, y1 - y0 + (2 * pad) + 1);
}

TempStr LaserTrailStateTemp(const LaserTrail* t, bool active) {
    bool pressed = t && t->pressed;
    bool drawing = t && t->drawing;
    int nStrokes = t ? len(t->strokeCounts) : 0;
    int nPoints = t ? len(t->points) : 0;
    return fmt("laserTrail active=%d pressed=%d drawing=%d strokes=%d points=%d\n", active ? 1 : 0, pressed ? 1 : 0,
               drawing ? 1 : 0, nStrokes, nPoints);
}
