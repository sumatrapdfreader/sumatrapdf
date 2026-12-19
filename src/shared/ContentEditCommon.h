/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Ported from the SumatraPDF+ fork by tinypocket
// (github.com/tinypocket/sumatrapdf, branch sumatraplus-ui-updates).

// "Edit page content" mode: select the text lines, pictures and shapes on a
// PDF page, then move, resize or delete them or change the text. This is the
// part both apps share (mouse / key logic, selection, applying edits); the
// edits themselves are in PdfContentEdit.cpp and painting, the retype box and
// the cursor are each app's ContentEdit.cpp.

namespace gpui {
struct Ctx;
struct El;
struct PaintCtx;
} // namespace gpui

struct ContentEditState;

bool IsContentEditOn(MainWindow*);
// a PDF with annotation support shown with a fixed layout
bool CanEditContent(MainWindow*);
void ToggleContentEdit(MainWindow*);
// also called on tab switch, document close / reload and when annotation
// placement or measuring starts
void ExitContentEdit(MainWindow*);
// MainWindow destructor
void DeleteContentEdit(MainWindow*);
// after undo / redo or any other change to the pages: drops what was loaded
// and the selection
void ContentEditForgetPages(MainWindow*);

// all points are canvas coordinates. Return true when the event was used (the
// canvas must not start a text selection or scroll); a press on empty space
// clears the selection and returns false.
bool ContentEditOnMouseDown(MainWindow*, int x, int y);
// leftDown: the left button really is down (a drag whose button went up unseen ends)
bool ContentEditOnMouseMove(MainWindow*, int x, int y, bool shift, bool leftDown);
// the mouse capture was taken away: ends a drag without making a change
void ContentEditOnCaptureChanged(MainWindow*);
bool ContentEditOnMouseUp(MainWindow*, int x, int y, bool shift);
bool ContentEditOnDoubleClick(MainWindow*, int x, int y);

enum class ContentEditCursor {
    Default,
    Move,
    SizeNWSE,
    SizeNESW,
};
// false: leave the cursor to the canvas
bool ContentEditCursorAt(MainWindow*, int x, int y, ContentEditCursor* out);

// keys the mode takes instead of shortcuts: Esc, and with an element selected
// Delete, Backspace, Enter, F2 and the arrows (no Ctrl / Alt)
bool ContentEditWantsKey(MainWindow*, int vk, bool ctrl, bool alt);
bool ContentEditOnKey(MainWindow*, int vk, bool shift);

// what to paint, in canvas coordinates
struct ContentEditPaint {
    bool hasHover = false;
    bool hasSel = false;
    bool dragging = false;
    bool showHandles = false;
    Rect hover;
    Rect sel;
    Rect ghost; // dashed, while dragging: where the element would land
    Rect handles[4];
};
bool ContentEditGetPaint(MainWindow*, ContentEditPaint*);

// the retype box
bool ContentEditIsEditing(MainWindow*);
// The app's box ended (Enter / Tab / focus lost: commit; Esc: cancel). text is
// what was typed, utf8. refocusFrame: give the keyboard focus back to the frame
// (not when the box lost it because the user went elsewhere).
void ContentEditFinishTextEdit(MainWindow*, bool commit, Str text, bool refocusFrame = true);

// for the test hook
bool ContentEditSelect(MainWindow*, int pageNo, int idx);
// "on=0|1 sel=page:idx hover=page:idx editing=0|1"
TempStr ContentEditStateTemp(MainWindow*);
// the selected element on screen, false if none
bool ContentEditSelectionRect(MainWindow*, Rect* out);
// what the UI does after a page's content was changed behind the mode's back
void ContentEditRefreshAfterEdit(MainWindow*);

// implemented by each app
// Opens the box over rc (canvas coordinates) with the text and a font that is
// fontPx high. false: couldn't.
bool ContentEditAppStartTextEdit(MainWindow*, Rect rc, Str text, int fontPx);
// Closes and destroys the box without calling ContentEditFinishTextEdit
void ContentEditAppEndTextEdit(MainWindow*, bool refocusFrame);
// capture the mouse while a button is down
void ContentEditAppCapture(MainWindow*, bool on);

// ng: painting, the cursor and the retype box as a gpui element
void PaintContentEditOverlay(MainWindow*, gpui::PaintCtx*);
// the mode's cursor for the pointer at the canvas point; false: not ours
bool ContentEditSetCursor(MainWindow*, int x, int y);
gpui::El* ContentEditTextEditBuild(MainWindow*, gpui::Ctx*);
