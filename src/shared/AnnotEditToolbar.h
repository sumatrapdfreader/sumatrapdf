/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

namespace gpui {
struct Ctx;
struct El;
} // namespace gpui

struct MainWindow;
struct WindowTab;
struct Annotation;
struct Gfx;
struct PlatformFont;
struct StrVec;
struct DisplayModel;

// A text markup annotation's (highlight's, underline's, ...) marker hugs its
// text lines, the outline of their union, instead of boxing its bounding rect.
// AnnotMarkRects: the marker's padded screen rects, one per line for text
// markup, else the bounding rect. AnnotMarkOutline: the outline of several as
// horizontal / vertical segments (dx or dy 0); false when each rect is drawn
// as a box instead (one rect, or too many).
void AnnotMarkRects(DisplayModel*, Annotation*, Vec<Rect>& out);
bool AnnotMarkOutline(const Vec<Rect>& rects, Vec<Rect>& segs);
// the annotation the context menu's element is, when its marker hugs lines
Annotation* ContextMenuMarkAnnot(Annotation* underCursor, RectF elRect, int elPageNo);
TempStr AnnotMarkTestTemp(MainWindow*, Str kind);

// the compact property row under the selected annotation ("Edit PDF" mode)
void UpdateAnnotEditToolbar(MainWindow*);
void HideAnnotEditToolbar(MainWindow*);
void RefreshAnnotEditToolbar(MainWindow*);
void DeleteAnnotEditToolbar(MainWindow*);
void SetAnnotEditToolbarClickPos(Annotation*, PointF pagePt);
gpui::El* AnnotEditToolbarBuild(MainWindow*, gpui::Ctx*);
TempStr AnnotEditToolbarStateTemp(MainWindow*);

// the contents editor inside the row; also what edits a free text annotation
void StartSelectedAnnotContentsEdit(MainWindow*);
bool IsEditingAnnotContents(MainWindow*);
void EndAnnotContentsEdit(bool accept);
void AnnotContentsKeepOnKillFocus(MainWindow*);
bool AnnotContentsEditJustEnded();
// Add Comment (CmdAddComment): the selected annotation's comment editor,
// leaving Edit PDF again when it closes if leaveEditPdf
void PostCommentEdit(MainWindow*, bool leaveEditPdf);
void AddCommentToAnnotation(MainWindow*, Annotation*);
// each app's contents editor calls this when an edit ends
void AnnotContentsEditEnded(MainWindow*);
// tests: types into the open contents editor
void SetAnnotContentsEditTextForTest(MainWindow*, Str);
TempStr CommentEditTestTemp(MainWindow*, Str action, Str text);
// free text is edited on the page, in a text box over the annotation
bool StartFreeTextInPlaceEdit(MainWindow*, Annotation*);
bool StartFreeTextInPlaceEditAt(MainWindow*, Point pt);
bool IsEditingFreeTextInPlace(MainWindow*);
void EndFreeTextInPlaceEdit(bool accept);
gpui::El* FreeTextInPlaceEditBuild(MainWindow*, gpui::Ctx*);

// the card with the properties of the annotation under the cursor, in Edit PDF
// ng: `mousePos` is the cursor on the canvas; orig asks GetCursorPos
void UpdateAnnotationHoverOverlay(MainWindow*, Point mousePos);
void HideAnnotationHoverOverlay(MainWindow*);
void RefreshAnnotationHoverOverlay(MainWindow*);
void DeleteAnnotationHoverOverlay(MainWindow*);
bool IsAnnotationHoverOverlayVisible(MainWindow*);
TempStr AnnotationHoverOverlayStateTemp(MainWindow*);
gpui::El* AnnotationHoverOverlayBuild(MainWindow*, gpui::Ctx*);

void DeleteAnnotationAndUpdateUI(WindowTab*, Annotation*);
// fromList: picked in the Annotations list, so don't show the property row
void SetSelectedAnnotation(WindowTab*, Annotation*, bool fromList = false);
// selects and shows the annotation after / before the selected one, or the one
// nearest the current page; wraps around at the ends of the document
void GoToAdjacentAnnotation(MainWindow*, bool next);
void RefreshAnnotationLists(WindowTab*);
void NotifyAnnotationsChanged(WindowTab*);
void StartLoadingAnnotationsForUi(WindowTab*);
void DeleteAnnotationFromUI(Annotation*);
void RefreshEditAnnotationsAfterEngineChange(WindowTab*);
void CloseAnnotationUiForTab(WindowTab*);

SeqStrings AnnotationIconNames(Annotation*);
SeqStrings AnnotEditorLineEndingStyles();
// "Highlight" / "Highlight  the quick brown fox" - what the annotation list and
// the command palette show for one annotation
TempStr AnnotationListRowTextTemp(Annotation*);

// Expanded annotation list rows (AnnotationsWindowExpanded), pre-DpiScale
constexpr int kExpandedRowPadX = 6;
constexpr int kExpandedRowPadY = 4;
constexpr int kExpandedTextGap = 2;

#if OS_WIN
void RepositionAnnotEditToolbar(MainWindow*);
void RepositionFreeTextInPlaceEdit(MainWindow*);
HBRUSH FreeTextInPlaceEditCtlColor(HWND edit, HDC hdc);
void FreeTextInPlaceEditCanvasPainted(MainWindow* win);
TempStr FreeTextInPlaceEditStateTemp(MainWindow*);
void DrawAnnotationListRow(Gfx*, PlatformFont*, Rect, Annotation*, const StrVec& filterWords, Vec<u8>& hlScratch,
                           Color colBg, Color colText, bool selected);
int MeasureAnnotListRowExpanded(PlatformFont*, int dx, Annotation*);
void DrawAnnotListRowExpanded(Gfx*, PlatformFont*, Rect, Annotation*, const StrVec& filterWords, Vec<u8>& hlScratch,
                              Color colBg, Color colText, bool selected);
void UpdateAnnotationHoverOverlay(MainWindow*, const Point* mousePos = nullptr);
void RepositionAnnotationHoverOverlay(MainWindow*);
#endif
TempStr AnnotEditorLayoutResultTemp(int* exitCodeOut = nullptr);
