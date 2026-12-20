/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// logical size of the laser pointer cursor. The dot itself is a small part of
// it, the rest is the glow fading out to fully transparent
constexpr int kLaserPointerCursorSize = 32;

void LaserPointerDotPixels(u32* pixels, int size);

// MouseMode zoom: a magnifying glass with a plus, the hot spot in the middle
// of the lens. Same logical size as the laser pointer.
void MagnifierCursorPixels(u32* pixels, int size);
Point MagnifierCursorHotSpot(int size);

void OpenHandCursorPixels(u32* pixels, int size);

#if OS_WIN
HCURSOR GetOpenHandCursor();
HCURSOR GetLaserPointerCursor();
HCURSOR GetMagnifierCursor();
void DeleteLaserPointerCursor();
#endif

// --- the laser trail ---
// While the laser pointer is on, dragging draws a glowing line over the page
// that fades away by itself, for circling or underlining something during a
// presentation. It's never saved. Points are in canvas pixels, so a scroll,
// zoom or tab switch clears the trail rather than leave it pointing at the
// wrong spot.

// how long a finished stroke stays fully visible, then how long it fades
constexpr int kLaserTrailHoldMs = 1000;
constexpr int kLaserTrailFadeMs = 600;

// the trail's layers, widest first: a translucent glow, the red core and a
// white-hot center, like the laser dot
constexpr Color kLaserTrailGlowColor = MkRgb(255, 16, 16);
constexpr Color kLaserTrailCoreColor = MkRgb(255, 40, 40);
constexpr Color kLaserTrailHotColor = MkRgb(255, 215, 215);

struct LaserTrail {
    Vec<Point> points;
    // how many of points each stroke has, in order
    Vec<int> strokeCounts;
    // per stroke, GetTickCount64() when the button was released; 0 while drawn
    Vec<u64> strokeEnds;
    // the left button is down with the laser on
    bool pressed = false;
    // the press moved far enough to be a stroke rather than a click
    bool drawing = false;
    Point downPt;

    // what the strokes were drawn over
    const void* tab = nullptr;
    // single page view turns the page without moving the viewport
    int pageNo = 0;
    Rect viewPort;
    float zoom = 0;
    int rotation = 0;
};

void LaserTrailClear(LaserTrail& t);
bool LaserTrailIsEmpty(const LaserTrail& t);
// clears the trail if the page moved under it since it was drawn. Returns true
// if it did.
bool LaserTrailSyncView(LaserTrail& t, const void* tab, int pageNo, Rect viewPort, float zoom, int rotation);
// a stroke from the press point to the first point far enough from it
void LaserTrailBeginStroke(LaserTrail& t, Point to);
// false if pt adds nothing (the same as the last point)
bool LaserTrailAddPoint(LaserTrail& t, Point pt);
void LaserTrailEndStroke(LaserTrail& t, u64 now);
// drops the strokes that faded out. True while some are still on screen and
// fading, so the caller keeps repainting.
bool LaserTrailExpire(LaserTrail& t, u64 now);
// 0 (gone) to 255 (fully visible): a stroke is opaque until kLaserTrailHoldMs
// after it ended, then fades out over kLaserTrailFadeMs
u8 LaserTrailStrokeAlpha(const LaserTrail& t, int stroke, u64 now);
// the bounds of every stroke, padded by pad, or an empty rect
Rect LaserTrailBounds(const LaserTrail& t, int pad);
// for tests: "laserTrail active= pressed= drawing= strokes= points=" and a newline
TempStr LaserTrailStateTemp(const LaserTrail* t, bool active);
