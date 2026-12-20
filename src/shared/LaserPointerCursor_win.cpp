/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Win.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"
#include "Settings.h"
#include "Theme.h"
#include "AppSettings.h"
#include "LaserPointerCursor.h"

#include "SumatraLog.h"

// The laser pointer and the magnifier: cursors drawn at run time, the same in
// orig and ng.

// a 32bpp cursor from the size*size premultiplied pixels <draw> writes
static HCURSOR CreateDrawnCursor(void (*draw)(u32*, int), int size, Point hotSpot) {
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = size;
    bmi.bmiHeader.biHeight = -size; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP hbmpColor = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hbmpColor || !bits) {
        DeleteObject(hbmpColor);
        return nullptr;
    }

    draw((u32*)bits, size);

    // 32bpp cursors carry their own alpha, but CreateIconIndirect still wants a
    // mask bitmap; an all-zero AND mask leaves the color bitmap in charge
    int maskBytesPerRow = ((size + 15) / 16) * 2;
    u8* maskBits = AllocArray<u8>(maskBytesPerRow * size);
    HBITMAP hbmpMask = CreateBitmap(size, size, 1, 1, maskBits);
    HCURSOR res = nullptr;
    if (hbmpMask) {
        ICONINFO ii{};
        ii.fIcon = FALSE;
        ii.xHotspot = (DWORD)hotSpot.x;
        ii.yHotspot = (DWORD)hotSpot.y;
        ii.hbmMask = hbmpMask;
        ii.hbmColor = hbmpColor;
        res = (HCURSOR)CreateIconIndirect(&ii);
        DeleteObject(hbmpMask);
    }
    DeleteObject(hbmpColor);
    free(maskBits);
    return res;
}

struct DrawnCursor {
    HCURSOR cursor = nullptr;
    int size = 0;
};

static DrawnCursor gCursorLaserPointer;
static DrawnCursor gCursorMagnifier;
static DrawnCursor gCursorOpenHand;

// the cursor is sized for the DPI of the window it's shown in, so it's
// re-created when the canvas moves to a monitor with a different scaling
static HCURSOR GetDrawnCursor(DrawnCursor& c, void (*draw)(u32*, int), Point (*hotSpot)(int)) {
    int size = DpiScale(kLaserPointerCursorSize);
    if (c.cursor && (c.size == size)) {
        return c.cursor;
    }
    HCURSOR cur = CreateDrawnCursor(draw, size, hotSpot(size));
    if (!cur) {
        // a cursor of the wrong size beats no cursor at all
        return c.cursor;
    }
    if (c.cursor) {
        DestroyCursor(c.cursor);
    }
    c.cursor = cur;
    c.size = size;
    return cur;
}

static Point CenterHotSpot(int size) {
    return Point(size / 2, size / 2);
}

HCURSOR GetLaserPointerCursor() {
    return GetDrawnCursor(gCursorLaserPointer, LaserPointerDotPixels, CenterHotSpot);
}

HCURSOR GetOpenHandCursor() {
    return GetDrawnCursor(gCursorOpenHand, OpenHandCursorPixels, CenterHotSpot);
}

HCURSOR GetMagnifierCursor() {
    return GetDrawnCursor(gCursorMagnifier, MagnifierCursorPixels, MagnifierCursorHotSpot);
}

static void DeleteDrawnCursor(DrawnCursor& c) {
    if (c.cursor) {
        DestroyCursor(c.cursor);
    }
    c = DrawnCursor{};
}

void DeleteLaserPointerCursor() {
    DeleteDrawnCursor(gCursorLaserPointer);
    DeleteDrawnCursor(gCursorMagnifier);
    DeleteDrawnCursor(gCursorOpenHand);
}
