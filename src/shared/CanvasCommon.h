/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// --- shared by CanvasCommon.cpp, orig's Canvas.cpp and ng's gui/DocCanvas.cpp ---

bool OpenEpubPreview(MainWindow*, Point);
bool CloseEpubPreview(MainWindow*);
bool EpubPreviewDown(MainWindow*, Point);
bool EpubPreviewMove(MainWindow*, Point);
bool EpubPreviewUp(MainWindow*, Point);
bool EpubPreviewWheel(MainWindow*, Point, int delta);

extern bool gLaserPointer;
extern bool gDisableInteractiveInverseSearch;
bool IsPointInSelection(MainWindow* win, Point pt);
int ScrollLineAmount(int configuredAmount);
void UpdateMiddleClickScrollSpeed(MainWindow* win, Point cursor);

// One per document canvas. Reset at the end of a precision touchpad gesture.
struct TouchpadScroll {
    enum class Direction {
        Pending,
        Vertical,
        Horizontal,
        Diagonal
    };
    Direction direction = Direction::Pending;
    PointF pending{};
    float turn = 0;

    PointF Filter(PointF delta, bool ending, bool inertia = false);
};

void SmoothScrollMotion(double& pos, double& velocity, double target, double dtMs);
void StartOrUpdateSmoothScrollY(MainWindow* win, int targetY);
bool SmoothScrollStep(MainWindow* win, double dtMs);
bool IsLineEndpointHandle(ResizeHandle handle);
bool IsVertexHandle(ResizeHandle handle);
bool IsPolyVertexType(AnnotationType tp);
int GetPolyVertexAt(DisplayModel* dm, Point pt, Annotation* annot);
Annotation* EditableSelectedAnnotation(WindowTab* tab);
ResizeHandle GetResizeHandleAt(MainWindow* win, Point pt, Annotation* annot);
Annotation* AnnotationLockingMouse(MainWindow* win);
RectF CalculateResizedRect(MainWindow* win, int x, int y);
extern bool gShowImages;
extern bool gShowFitContentArea;
Color ColorForPdfPageBox(PdfPageBoxKind kind);
Point PdfPageBoxLabelPos(const Rect& r, PdfPageBoxKind kind);
bool IsFullPageImage(DisplayModel* dm, IPageElement* el, int pageNo);
void ZoomByMouseWheel(MainWindow* win, int delta, Point pt);
int WheelPageTurnDir(MainWindow* win, int delta, int turnDelta);

template <typename T>
void MakeFullScrollbar(T& si) {
    si.nPos = 0;
    si.nMin = 0;
    si.nMax = 99;
    si.nPage = 100;
}

// the canvas window's mouse capture, timers and coordinates; implemented by each app
void CanvasSetCapture(MainWindow* win, bool capture);
void CanvasStartTimer(MainWindow* win, int id, int ms);
void CanvasKillTimer(MainWindow* win, int id);
void CanvasTrackMouseLeave(MainWindow* win);
void CanvasRelayoutAutoScroll(MainWindow* win);
// the frames that advance a smooth scroll with SmoothScrollStep()
void CanvasStartSmoothScrollFrames(MainWindow* win);
void StopSmoothScroll(MainWindow* win);
bool CanvasClientToScreen(MainWindow* win, Rect r, Rect& out);
