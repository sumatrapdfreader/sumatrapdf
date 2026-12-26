/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

Rect LayoutSplitCanvas(MainWindow* win, Rect full);
void UpdateDeltaPerLine();

// home page paints since start, read by -dbg-control WaitHomePainted
extern int gHomePagePaintCount;

LRESULT CALLBACK WndProcCanvas(HWND, UINT, WPARAM, LPARAM);
LRESULT WndProcCanvasAbout(MainWindow*, HWND, UINT, WPARAM, LPARAM);
bool IsDragDistance(int x1, int x2, int y1, int y2);
bool NudgeSelectedAnnotation(MainWindow*, WPARAM key);
void FinishAnnotationNudge(MainWindow*);
void StartAutoScrollAtCursor(MainWindow*);
void ScrollCanvasFromTouchpad(MainWindow*, Point delta);
bool ShowImageOutlines();
void ToggleShowImageOutlines();
bool ShowTransparencyGrid();
void ToggleTransparencyGrid();
bool ShowPageGrid();
void TogglePageGrid();
void SetShowPageGrid(bool);
void RedrawAllWindows();
bool ShowFitContentArea();
void ToggleShowFitContentArea();
bool IsLaserPointerActive();
void ToggleLaserPointer(MainWindow*);
void DeleteLaserPointerCursor();
void DrawCanvasKeyboardFocusIfNeeded(MainWindow* win, HDC hdc);
void InvalidateCanvasKeyboardFocus(MainWindow* win);

extern Kind kNotifAnnotation;

void RegisterCanvasDropTarget(HWND hwndCanvas);
void RevokeCanvasDropTarget(HWND hwndCanvas);
void FillCanvasThemeBackground(HWND hwndCanvas);
void DisconnectLastDragDataObject();

// mouse wheel smooth scrolling: a step for the next frame
constexpr UINT_PTR kSmoothScrollTimerID = 6;
constexpr UINT kWmSmoothScrollFrame = WM_APP + 60;
void StopSmoothScroll(MainWindow* win);
// Debounce for relabeling keyboard link targets after scrolling (issue #2629)
constexpr UINT_PTR kLinkFollowTimerID = 11;
constexpr uint kLinkFollowRecomputeDelayInMs = 300;
// Blink for the keyboard text selection caret (issues #4684, #4116)
constexpr UINT_PTR kTextSelectCaretTimerID = 12;
// Debounce for popping up the floating selection toolbar after a selection
constexpr UINT_PTR kSelectionToolbarShowTimerID = 13;
constexpr uint kSelectionToolbarShowDelayInMs = 500;
// A finger held still selects the word under it (issue #538). Touch reaches us
// either as a gesture stream or as synthesized mouse messages, so the hold is
// detected both ways; this timer is the mouse-message half.
constexpr UINT_PTR kTouchLongPressTimerID = 14;
// Debounce PDF page rendering while an annotation resize is in progress.
constexpr UINT_PTR kAnnotationResizeRerenderTimerID = 15;
constexpr uint kAnnotationResizeRerenderDelayMs = 125;
// Debounce re-rendering the page while arrow keys move an annotation
constexpr UINT_PTR kAnnotationNudgeTimerID = 17;
constexpr uint kAnnotationNudgeDelayMs = 150;
// Fades out the laser pointer's trail
constexpr UINT_PTR kLaserTrailTimerID = 21; // 20 is Canvas.cpp's kTouchpadTimerId
// ticks the card of a hovered comment (AnnotTextPopup.cpp)
constexpr UINT_PTR kCommentHoverTimerID = 22;
// an ink stroke held still snaps to a shape (AnnotPlacement.cpp)
constexpr UINT_PTR kInkHoldTimerID = 23;
void CommentHoverOnTimer(MainWindow*);

void CancelAnnotationResizeRerender(MainWindow* win);
