/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Pixmap.h"
#include "base/GuessFileType.h"
#include "base/Timer.h"

#include "gui/UIModels.h"

#include "Settings.h"
#include "DisplayMode.h"
#include "Annotation.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "AppSettings.h"
#include "TextSelection.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "Selection.h"
#include "CanvasCommon.h"

#include "SumatraLog.h"

// A tab owns its preview pixels. Moving or zooming the preview never changes
// the ebook layout, scroll position or navigation history.
Rect EpubImagePreview::Bounds(Size vp) {
    float fit = std::min((float)vp.dx / image->width, (float)vp.dy / image->height);
    int w = std::max(1, (int)roundf(image->width * fit * 0.96f * zoom));
    int h = std::max(1, (int)roundf(image->height * fit * 0.96f * zoom));
    int maxX = std::max(0, (w - vp.dx) / 2);
    int maxY = std::max(0, (h - vp.dy) / 2);
    pan.x = limitValue(pan.x, -maxX, maxX);
    pan.y = limitValue(pan.y, -maxY, maxY);
    return {(vp.dx - w) / 2 + pan.x, (vp.dy - h) / 2 + pan.y, w, h};
}

bool OpenEpubPreview(MainWindow* win, Point pt) {
    WindowTab* tab = win->CurrentTab();
    if (!IsEpubDoc(tab) || !win->AsFixed() || tab->preview.image) {
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    // Hit-test again on release. A link around an illustration takes precedence.
    IPageElement* el = dm->GetElementAtPos(pt, nullptr);
    if (!el || !el->Is(kindPageElementImage)) {
        return false;
    }
    tab->preview.image = PageElementImagePixmap(dm->GetEngine(), el);
    if (!tab->preview.image) {
        return false;
    }
    ScheduleRepaint(win, 0);
    return true;
}

static EpubImagePreview* ActivePreview(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    return tab && tab->preview.image ? &tab->preview : nullptr;
}

bool CloseEpubPreview(MainWindow* win) {
    auto* p = ActivePreview(win);
    if (!p) {
        return false;
    }
    bool pressed = p->pressed;
    FreePixmap(p->image);
    *p = {};
    if (pressed) {
        CanvasSetCapture(win, false);
    }
    ScheduleRepaint(win, 0);
    return true;
}

bool EpubPreviewDown(MainWindow* win, Point pt) {
    auto* p = ActivePreview(win);
    if (!p) {
        return false;
    }
    p->pressed = true;
    p->dragged = false;
    p->start = p->last = pt;
    CanvasSetCapture(win, true);
    return true;
}

bool EpubPreviewMove(MainWindow* win, Point pt) {
    auto* p = ActivePreview(win);
    if (!p) {
        return false;
    }
    if (p->pressed && (p->dragged || abs(pt.x - p->start.x) > 3 || abs(pt.y - p->start.y) > 3)) {
        p->dragged = true;
        p->pan.x += pt.x - p->last.x;
        p->pan.y += pt.y - p->last.y;
        p->last = pt;
        ScheduleRepaint(win, 0);
    }
    return true;
}

bool EpubPreviewUp(MainWindow* win, Point pt) {
    auto* p = ActivePreview(win);
    if (!p) {
        return false;
    }
    if (p->pressed) {
        EpubPreviewMove(win, pt);
        if (!p->dragged) {
            return CloseEpubPreview(win);
        }
        p->pressed = false;
        CanvasSetCapture(win, false);
    }
    return true;
}

bool EpubPreviewWheel(MainWindow* win, Point pt, int delta) {
    auto* p = ActivePreview(win);
    if (!p) {
        return false;
    }
    Size vp = win->AsFixed()->GetViewPort().Size();
    float next = limitValue(p->zoom * powf(1.2f, delta / 120.f), 1.f, 16.f);
    float scale = next / p->zoom;
    p->pan.x += (int)roundf((pt.x - vp.dx / 2 - p->pan.x) * (1 - scale));
    p->pan.y += (int)roundf((pt.y - vp.dy / 2 - p->pan.y) * (1 - scale));
    p->zoom = next;
    p->Bounds(vp);
    ScheduleRepaint(win, 0);
    return true;
}

// Canvas logic that orig's Canvas.cpp and ng's gui/DocCanvas.cpp share: hit
// testing annotation resize handles and polygon vertices, the resized
// rectangle, the debug overlays' switches and PDF page box colors.

// A laser pointer is a session mode, not a setting: it's turned on to point
// things out during a presentation and off again afterwards, and an app that
// started up with the mouse cursor replaced by a red dot would look broken.
bool gLaserPointer = false;
// toggled by CmdToggleInverseSearch: a click no longer does inverse search
bool gDisableInteractiveInverseSearch = false;

bool IsLaserPointerActive() {
    return gLaserPointer;
}

bool IsPointInSelection(MainWindow* win, Point pt) {
    WindowTab* tab = win->CurrentTab();
    if (!tab || !tab->selectionOnPage) {
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return false;
    }
    for (SelectionOnPage& sel : *tab->selectionOnPage) {
        Rect r = sel.GetRect(dm);
        if (r.Contains(pt)) {
            return true;
        }
    }
    return false;
}

PointF TouchpadScroll::Filter(PointF delta, bool ending, bool inertia) {
    // Measure the initial displacement over a few pixels so a noisy first
    // sample doesn't pick the axis. Keep the whole movement of short swipes.
    constexpr float startDistance = 4;
    constexpr float turnDistance = 10;
    if (!ending && delta.x == 0 && delta.y == 0) {
        return {};
    }
    if (direction == Direction::Pending) {
        pending.x += delta.x;
        pending.y += delta.y;
        float x = fabsf(pending.x);
        float y = fabsf(pending.y);
        if (!ending && std::max(x, y) < startDistance) {
            return {};
        }
        delta = pending;
        direction = y >= 2 * x ? Direction::Vertical : x >= 2 * y ? Direction::Horizontal : Direction::Diagonal;
    }
    if (direction != Direction::Diagonal) {
        bool vertical = direction == Direction::Vertical;
        float& across = vertical ? delta.x : delta.y;
        float along = vertical ? delta.y : delta.x;
        // A single sideways wobble shouldn't unlock a long vertical swipe.
        if (!inertia && fabsf(across) > 2 * fabsf(along)) {
            turn += across;
        } else {
            turn = 0;
        }
        if (fabsf(turn) >= turnDistance) {
            direction = vertical ? Direction::Horizontal : Direction::Vertical;
            delta = vertical ? PointF(turn, 0) : PointF(0, turn);
            turn = 0;
        } else {
            across = 0;
        }
    }
    if (ending) {
        *this = {};
    }
    return delta;
}

// --- smooth scrolling ---

// A critically damped spring pulls the view to the target. It keeps its speed
// when a wheel notch moves the target and starts from standstill, so a turning
// wheel scrolls evenly: easing that starts at full speed (an exponential chase)
// pulses with every notch (#6719).
//
// per second: 95% of the way is done after 4.74 / kSmoothScrollRate, 200 ms
constexpr double kSmoothScrollRate = 24.0;
// close and slow enough to end at the target
constexpr double kSmoothScrollSnapPx = 0.5;
constexpr double kSmoothScrollSnapPxPerSec = 30;
// a stall doesn't make the view jump
constexpr double kSmoothScrollMaxStepMs = 50;

// exact for any dtMs: the motion is the same at every frame rate
void SmoothScrollMotion(double& pos, double& velocity, double target, double dtMs) {
    double dt = dtMs / 1000.0;
    double dist = pos - target;
    double c = velocity + kSmoothScrollRate * dist;
    double decay = exp(-kSmoothScrollRate * dt);
    double newDist = (dist + c * dt) * decay;
    if (dist * newDist < 0) {
        // the target came closer while moving fast: end there, don't swing back
        newDist = 0;
        velocity = 0;
    } else {
        velocity = (velocity - kSmoothScrollRate * c * dt) * decay;
    }
    pos = target + newDist;
}

// While the view is moving only the target changes.
void StartOrUpdateSmoothScrollY(MainWindow* win, int targetY) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    int current = dm->yOffset();
    if (current == targetY && !win->scrollAnimActive) {
        return;
    }
    win->scrollTargetY = targetY;
    win->scrollAnimDm = dm;
    win->scrollAnimViewChanges = dm->viewChanges;
    if (win->scrollAnimActive) {
        return;
    }
    win->scrollAnimY = (double)current;
    win->scrollAnimVelocity = 0;
    win->scrollAnimActive = true;
    CanvasStartSmoothScrollFrames(win);
}

// Moves the view by the time since the last step.
// Returns true when that was the last step and the view is where it stays.
bool SmoothScrollStep(MainWindow* win, double dtMs) {
    if (!win->scrollAnimActive) {
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    // another tab, or a new layout (display mode, zoom, rotation): the target is stale
    if (!dm || dm != win->scrollAnimDm || dm->viewChanges != win->scrollAnimViewChanges) {
        StopSmoothScroll(win);
        return false;
    }
    int viewY = dm->yOffset();
    if (fabs(win->scrollAnimY - (double)viewY) > 1.5) {
        // something else moved the view
        win->scrollAnimY = (double)viewY;
    }

    int target = win->scrollTargetY;
    bool scrollingDown = target > win->scrollAnimY;
    dtMs = limitValue(dtMs, 0.0, kSmoothScrollMaxStepMs);
    SmoothScrollMotion(win->scrollAnimY, win->scrollAnimVelocity, (double)target, dtMs);
    bool done = fabs((double)target - win->scrollAnimY) < kSmoothScrollSnapPx &&
                fabs(win->scrollAnimVelocity) < kSmoothScrollSnapPxPerSec;
    int y = done ? target : (int)lround(win->scrollAnimY);
    if (y != viewY) {
        dm->ScrollYTo(y);
        // clamped at a document edge: the target can't be reached
        done = done || dm->yOffset() != y;
    }
    if (done) {
        StopSmoothScroll(win);
        // The input handler checked before the animated view reached the bottom.
        if (scrollingDown && dm->IsAtDocumentEnd()) {
            OnDocumentVerticalScrollIntent(win, true);
        }
    }
    return done;
}

// Size of resize handle hit area (in pixels)
constexpr int kResizeHandleSize = 8;

int ScrollLineAmount(int configuredAmount) {
    return configuredAmount > 0 ? configuredAmount : 16;
}

static float MiddleClickScrollSpeed(int delta, int extent, float acceleration) {
    float speed = (float)delta / kSelectSmoothScrollSlowDownFactor;
    if (extent <= 0 || acceleration <= 0 || !isfinite(acceleration)) {
        return speed;
    }
    // A full canvas spans 'acceleration' doublings. Stop increasing the
    // multiplier outside the canvas or after four doublings (16x).
    float distance = std::min(fabsf((float)delta) / (float)extent, 1.f);
    float exponent = std::min(distance * std::min(acceleration, 10.f), 4.f);
    return speed * exp2f(exponent);
}

void UpdateMiddleClickScrollSpeed(MainWindow* win, Point cursor) {
    float acceleration = gSettings->middleClickScrollAcceleration;
    win->xScrollSpeed = MiddleClickScrollSpeed(cursor.x - win->dragStart.x, win->canvasRc.dx, acceleration);
    win->yScrollSpeed = MiddleClickScrollSpeed(cursor.y - win->dragStart.y, win->canvasRc.dy, acceleration);
}

#if IS_DEBUG && !defined(SUMATRA_NG)
bool Canvas_UnitTestMiddleClickScrollSpeed() {
    return MiddleClickScrollSpeed(9, 100, 0) == 0.9f && MiddleClickScrollSpeed(-25, 100, -1) == -2.5f &&
           MiddleClickScrollSpeed(0, 100, 8) == 0 && MiddleClickScrollSpeed(50, 0, 2) == 5 &&
           MiddleClickScrollSpeed(40, 100, 2.5f) == 8 && MiddleClickScrollSpeed(-40, 100, 2.5f) == -8 &&
           MiddleClickScrollSpeed(50, 100, 8) == 80 && MiddleClickScrollSpeed(100, 100, 10) == 160 &&
           MiddleClickScrollSpeed(10, 100, 99) == 2 && MiddleClickScrollSpeed(200, 100, 2) == 80;
}
#endif

bool IsLineEndpointHandle(ResizeHandle handle) {
    return handle == ResizeHandle::LineStart || handle == ResizeHandle::LineEnd;
}

bool IsVertexHandle(ResizeHandle handle) {
    return handle == ResizeHandle::Vertex;
}

bool IsPolyVertexType(AnnotationType tp) {
    return tp == AnnotationType::PolyLine || tp == AnnotationType::Polygon;
}

// Line annotations: hit-test the two endpoints, not the bounding-box handles.
static ResizeHandle GetLineEndpointHandleAt(DisplayModel* dm, Point pt, Annotation* annot) {
    PointF start, end;
    if (!GetLinePoints(annot, start, end)) {
        return ResizeHandle::None;
    }
    Point startPt = dm->CvtToScreen(annot->pageNo, start);
    Point endPt = dm->CvtToScreen(annot->pageNo, end);
    int hs = kResizeHandleSize;
    auto dist = [&](Point p) { return std::max(abs(pt.x - p.x), abs(pt.y - p.y)); };
    int dStart = dist(startPt);
    int dEnd = dist(endPt);
    if (dStart <= hs && dStart <= dEnd) {
        return ResizeHandle::LineStart;
    }
    if (dEnd <= hs) {
        return ResizeHandle::LineEnd;
    }
    return ResizeHandle::None;
}

// PolyLine / Polygon: hit-test each vertex. Returns index, or -1.
int GetPolyVertexAt(DisplayModel* dm, Point pt, Annotation* annot) {
    if (!annot || !IsPolyVertexType(annot->type)) {
        return -1;
    }
    Vec<PointF> pts = GetVertices(annot);
    int n = len(pts);
    if (n == 0) {
        return -1;
    }
    int hs = kResizeHandleSize;
    int best = -1;
    int bestDist = hs + 1;
    for (int i = 0; i < n; i++) {
        Point p = dm->CvtToScreen(annot->pageNo, pts[i]);
        int d = std::max(abs(pt.x - p.x), abs(pt.y - p.y));
        if (d <= hs && d < bestDist) {
            best = i;
            bestDist = d;
        }
    }
    return best;
}

// A search result is marked for navigation. Outside Edit PDF, keep it out of
// drag, resize and arrow-key handling while still allowing a newly placed
// annotation to be adjusted (#6807).
Annotation* EditableSelectedAnnotation(WindowTab* tab) {
    if (!tab || (tab->selectedFromList && !tab->win->pdfAnnotationsToolbarEnabled)) {
        return nullptr;
    }
    return tab->selectedAnnotation;
}

// Get the resize handle at the given point for the selected annotation
ResizeHandle GetResizeHandleAt(MainWindow* win, Point pt, Annotation* annot) {
    if (!annot) {
        return ResizeHandle::None;
    }

    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return ResizeHandle::None;
    }

    int pageNo = annot->pageNo;
    if (!dm->PageVisible(pageNo)) {
        return ResizeHandle::None;
    }

    if (annot->type == AnnotationType::Line) {
        return GetLineEndpointHandleAt(dm, pt, annot);
    }
    if (IsPolyVertexType(annot->type)) {
        return GetPolyVertexAt(dm, pt, annot) >= 0 ? ResizeHandle::Vertex : ResizeHandle::None;
    }
    if (annot->type == AnnotationType::Redact && len(GetQuadPointsAsRect(annot)) > 0) {
        // text-selection marks are a set of quads, not a stretchable rect
        return ResizeHandle::None;
    }

    Rect rect = dm->CvtToScreen(pageNo, GetRect(annot));
    int hs = kResizeHandleSize;

    bool nearLeft = pt.x >= rect.x - hs && pt.x <= rect.x + hs;
    bool nearRight = pt.x >= rect.x + rect.dx - hs && pt.x <= rect.x + rect.dx + hs;
    bool nearTop = pt.y >= rect.y - hs && pt.y <= rect.y + hs;
    bool nearBottom = pt.y >= rect.y + rect.dy - hs && pt.y <= rect.y + rect.dy + hs;
    bool betweenX = pt.x >= rect.x + hs && pt.x <= rect.x + rect.dx - hs;
    bool betweenY = pt.y >= rect.y + hs && pt.y <= rect.y + rect.dy - hs;

    // clang-format off
    // corners have priority over edges
    if (nearLeft  && nearTop)    return ResizeHandle::TopLeft;
    if (nearRight && nearTop)    return ResizeHandle::TopRight;
    if (nearRight && nearBottom) return ResizeHandle::BottomRight;
    if (nearLeft  && nearBottom) return ResizeHandle::BottomLeft;
    // edges
    if (betweenX  && nearTop)    return ResizeHandle::Top;
    if (nearRight && betweenY)   return ResizeHandle::Right;
    if (betweenX  && nearBottom) return ResizeHandle::Bottom;
    if (nearLeft  && betweenY)   return ResizeHandle::Left;
    // clang-format on

    return ResizeHandle::None;
}

// Edit PDF with an annotation selected (its toolbar is up): the mouse works only
// on that annotation, and a click anywhere else just deselects it
Annotation* AnnotationLockingMouse(MainWindow* win) {
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    Annotation* annot = tab ? tab->selectedAnnotation : nullptr;
    if (!win || !win->pdfAnnotationsToolbarEnabled || !AnnotationIsLive(annot)) {
        return nullptr;
    }
    return annot;
}

// Helper function to calculate new rectangle during resize
RectF CalculateResizedRect(MainWindow* win, int x, int y) {
    DisplayModel* dm = win->AsFixed();
    Annotation* annot = win->annotationBeingDragged;
    int pageNo = PageNo(annot);

    // Convert screen coordinates to page coordinates
    Rect screenPt{x, y, 1, 1};
    RectF pagePt = dm->CvtFromScreen(screenPt, pageNo);

    RectF orig = win->annotationOriginalRect;
    RectF r = orig;

    Point startPt = win->dragStart;
    Rect startScreen{startPt.x, startPt.y, 1, 1};
    RectF startPage = dm->CvtFromScreen(startScreen, pageNo);

    float deltaX = pagePt.x - startPage.x;
    float deltaY = pagePt.y - startPage.y;

    const float minSize = 10.0F;
    auto handle = (ResizeHandle)win->resizeHandle;

    bool moveLeft =
        handle == ResizeHandle::TopLeft || handle == ResizeHandle::Left || handle == ResizeHandle::BottomLeft;
    bool moveRight =
        handle == ResizeHandle::TopRight || handle == ResizeHandle::Right || handle == ResizeHandle::BottomRight;
    bool moveTop = handle == ResizeHandle::TopLeft || handle == ResizeHandle::Top || handle == ResizeHandle::TopRight;
    bool moveBottom =
        handle == ResizeHandle::BottomLeft || handle == ResizeHandle::Bottom || handle == ResizeHandle::BottomRight;

    if (moveLeft) {
        r.x = orig.x + deltaX;
        r.dx = orig.dx - deltaX;
        if (r.dx < minSize) {
            r.x = orig.x + orig.dx - minSize;
            r.dx = minSize;
        }
    }
    if (moveRight) {
        r.dx = orig.dx + deltaX;
        r.dx = std::max(r.dx, minSize);
    }
    if (moveTop) {
        r.y = orig.y + deltaY;
        r.dy = orig.dy - deltaY;
        if (r.dy < minSize) {
            r.y = orig.y + orig.dy - minSize;
            r.dy = minSize;
        }
    }
    if (moveBottom) {
        r.dy = orig.dy + deltaY;
        r.dy = std::max(r.dy, minSize);
    }

    float aspect = win->annotationResizeAspectRatio;
    if (aspect > 0) {
        bool widthDriven = moveLeft || moveRight;
        if (widthDriven && (moveTop || moveBottom)) {
            float widthChange = orig.dx > 0 ? fabsf(r.dx - orig.dx) / orig.dx : 0;
            float heightChange = orig.dy > 0 ? fabsf(r.dy - orig.dy) / orig.dy : 0;
            widthDriven = widthChange >= heightChange;
        }
        if (widthDriven) {
            r.dx = std::max(r.dx, minSize * aspect);
            r.dy = r.dx / aspect;
        } else {
            r.dy = std::max(r.dy, minSize);
            r.dx = r.dy * aspect;
        }

        if (moveLeft) {
            r.x = orig.x + orig.dx - r.dx;
        } else if (moveRight) {
            r.x = orig.x;
        } else {
            r.x = orig.x + ((orig.dx - r.dx) / 2);
        }
        if (moveTop) {
            r.y = orig.y + orig.dy - r.dy;
        } else if (moveBottom) {
            r.y = orig.y;
        } else {
            r.y = orig.y + ((orig.dy - r.dy) / 2);
        }
    }

    return r;
}

// CmdToggleImages. Like showLinks this is a debug aid (both live in the debug
// menu, so both are debug / pre-release only), and like it the outlines are
// only drawn, never saved - see CmdToggleImages in FrameOnCommand
bool gShowImages = false;

// CmdToggleImages: outline images the way showLinks outlines links (debug aid)
bool ShowImageOutlines() {
    return gShowImages;
}

void ToggleShowImageOutlines() {
    gShowImages = !gShowImages;
}

// CmdToggleTransparencyGrid: Acrobat-style checkerboard under the page so
// transparent PDFs (white art on a hole) are visible. Session-only, not saved.
static bool gShowTransparencyGrid = false;

bool ShowTransparencyGrid() {
    return gShowTransparencyGrid;
}

void ToggleTransparencyGrid() {
    gShowTransparencyGrid = !gShowTransparencyGrid;
}

// CmdDebugShowFitContentArea. Like gShowImages, a debug-only visualization that
// is drawn but never saved to settings
bool gShowFitContentArea = false;

void ToggleShowFitContentArea() {
    gShowFitContentArea = !gShowFitContentArea;
}

bool ShowFitContentArea() {
    return gShowFitContentArea;
}

Color ColorForPdfPageBox(PdfPageBoxKind kind) {
    switch (kind) {
        case PdfPageBoxKind::Media:
            return MkRgb(0x20, 0x20, 0x20);
        case PdfPageBoxKind::Crop:
            return MkRgb(0xc0, 0x20, 0x20);
        case PdfPageBoxKind::Bleed:
            return MkRgb(0x20, 0x40, 0xc0);
        case PdfPageBoxKind::Trim:
            return MkRgb(0x10, 0x90, 0x20);
        case PdfPageBoxKind::Art:
            return MkRgb(0xc0, 0x80, 0x00);
    }
    return kColBlack;
}

// Place the label so coincident boxes (crop == media, etc.) stay readable.
Point PdfPageBoxLabelPos(const Rect& r, PdfPageBoxKind kind) {
    constexpr int kPad = 3;
    switch (kind) {
        case PdfPageBoxKind::Media:
            return Point(r.x + kPad, r.y + kPad);
        case PdfPageBoxKind::Crop:
            return Point(r.x + r.dx - kPad, r.y + kPad);
        case PdfPageBoxKind::Bleed:
            return Point(r.x + kPad, r.y + r.dy - kPad);
        case PdfPageBoxKind::Trim:
            return Point(r.x + r.dx - kPad, r.y + r.dy - kPad);
        case PdfPageBoxKind::Art:
            return Point(r.x + (r.dx / 2), r.y + kPad);
    }
    return r.TL();
}

// a full-page image (e.g. a scanned page) shouldn't start an image drag-out:
// there click-and-drag is expected to pan the page (issue #5754). detect it by
// comparing the image's area to the page's.
bool IsFullPageImage(DisplayModel* dm, IPageElement* el, int pageNo) {
    // in image documents every page is a full-page image and dragging
    // it out to another app is the expected behavior
    Kind k = dm->GetEngine()->kind;
    if (k == kindEngineImage || k == kindEngineImageDir || k == kindEngineComicBooks) {
        return false;
    }
    if (!dm->ValidPageNo(pageNo)) {
        return false;
    }
    RectF pageRc = dm->GetEngine()->PageMediabox(pageNo);
    float pageArea = pageRc.dx * pageRc.dy;
    if (pageArea <= 0) {
        return false;
    }
    RectF imgRc = el->GetRect();
    float imgArea = imgRc.dx * imgRc.dy;
    return imgArea >= 0.8f * pageArea;
}

void ZoomByMouseWheel(MainWindow* win, int delta, Point pt) {
    StopSmoothScroll(win);
    win->dragStartPending = false; // suppress the context menu after right-button zoom

    // Both apps report a full notch as 120.
    constexpr int notch = 120;
    float step = gSettings->zoomWheelIncrement;
    bool customStep = isfinite(step) && step > 0;
    if (!customStep) {
        // Preserve ZoomLevels (#5662) and the old relative wheel step unless overridden.
        if (gSettings->zoomIncrement <= 0) {
            // a precision wheel or touchpad sends a notch as many small deltas
            static TimeStamp lastStepMsgTime{};
            static u64 stepTabId = 0;
            static int accumDelta = 0;
            u64 id = win->CurrentTab()->lifetimeId;
            bool reversed = (delta < 0) != (accumDelta < 0);
            if (stepTabId != id || reversed || TimeSinceInMs(lastStepMsgTime) >= 500.0) {
                accumDelta = 0;
            }
            stepTabId = id;
            lastStepMsgTime = TimeGet();
            accumDelta += delta;
            for (; std::abs(accumDelta) >= notch; accumDelta += delta < 0 ? notch : -notch) {
                float zoom = win->ctrl->GetNextZoomStep(delta < 0 ? kZoomMin : kZoomMax);
                SmartZoom(win, zoom, &pt, false);
            }
            return;
        }
        step = 10;
    }

    // Events less than 150 ms apart are one gesture, relative to its starting zoom.
    static TimeStamp lastWheelMsgTime{};
    static u64 tabId = 0;
    static float initialZoom = 0;
    static double percent = 0;
    auto* tab = win->CurrentTab();
    if (tabId != tab->lifetimeId || TimeSinceInMs(lastWheelMsgTime) >= 150.0) {
        tabId = tab->lifetimeId;
        initialZoom = win->ctrl->GetZoomVirtual(true);
        percent = 0;
    }
    lastWheelMsgTime = TimeGet();

    // Keep fine touchpad deltas unchanged.
    if (delta == notch || delta == -notch || (customStep && delta % notch == 0)) {
        percent += (delta / notch) * (double)step;
    } else {
        percent += delta;
    }
    double factor = 1.0 + std::abs(percent) / 100.0;
    double zoom = percent < 0 ? initialZoom / factor : initialZoom * factor;
    SmartZoom(win, (float)std::clamp(zoom, (double)kZoomMin, (double)kZoomMax), &pt, false);
}

// accumulates wheel travel; 1 to turn to the previous page, -1 to the next, 0 to stay
int WheelPageTurnDir(MainWindow* win, int delta, int turnDelta) {
    win->wheelAccumDelta += delta;
    if (win->wheelAccumDelta >= turnDelta) {
        win->wheelAccumDelta -= turnDelta;
        return 1;
    }
    if (win->wheelAccumDelta <= -turnDelta) {
        win->wheelAccumDelta += turnDelta;
        return -1;
    }
    return 0;
}
