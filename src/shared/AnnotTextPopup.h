/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

namespace gpui {
struct Ctx;
struct El;
} // namespace gpui

struct MainWindow;
struct Annotation;

bool AnnotationHasText(Annotation*);
bool ShowAnnotationTextPopup(MainWindow*, Annotation*);
void HideAnnotationTextPopup(MainWindow*);
void HideAnnotationTextPopupFor(MainWindow*, Annotation*);
bool IsAnnotationTextPopupShown(MainWindow*);
bool IsAnnotationTextPopupShownFor(MainWindow*, Annotation*);
void RepositionAnnotationTextPopup(MainWindow*);
#if !defined(SUMATRA_NG)
void AnnotTextPopupLanguageChanged(MainWindow*);
#endif
void DeleteAnnotationTextPopup(MainWindow*);
gpui::El* AnnotTextPopupBuild(MainWindow*, gpui::Ctx*);

// Hovering text markup that has a comment shows its card after a pause and
// hides it once the pointer has left both the markup and the card. Each app
// drives CommentHoverTick (orig a canvas timer, ng the shell's tick).
bool ShowAnnotationTextPopupFromHover(MainWindow*, Annotation*);
bool IsAnnotationTextPopupFromHover(MainWindow*);
bool IsMouseOverAnnotationTextPopup(MainWindow*);
Annotation* AnnotationTextPopupAnnot(MainWindow*);
bool IsCommentHoverTarget(MainWindow*, Annotation*);
bool AnnotationTakesHover(MainWindow*);
void CommentHoverTick(MainWindow*, int elapsedMs);
bool CommentHoverNeedsTick(MainWindow*);
// orig: starts the canvas timer that ticks the hover; ng ticks every frame
void CommentHoverArmTimer(MainWindow*);
// the card was closed by the user: don't show it again while still hovered
void CommentHoverDismissed(MainWindow*, Annotation*);
void CommentHoverForget(MainWindow*);
void DeleteCommentHover(MainWindow*);
// the card's actions: the comment editor, and recoloring with a preset
void AnnotTextPopupEdit(MainWindow*);
bool AnnotTextPopupSetColor(MainWindow*, int presetIdx);
bool AnnotTextPopupHasSwatches(MainWindow*);
// each app re-reads the markup's color for the ringed swatch
void AnnotTextPopupColorChanged(MainWindow*);
TempStr CommentHoverTestTemp(MainWindow*, Str action, Str arg);
