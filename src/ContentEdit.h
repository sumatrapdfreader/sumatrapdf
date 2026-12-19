/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// "Edit page content" mode, the Windows side: painting the outlines, the box
// for retyping text, the cursor and the mouse capture. The logic is in
// shared/ContentEditCommon.cpp.

void PaintContentEditOverlay(MainWindow*, HDC);
// the mode's cursor for the pointer at the canvas point; false: not ours
bool ContentEditSetCursor(MainWindow*, int x, int y);
