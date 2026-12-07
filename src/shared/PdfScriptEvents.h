/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

// Shows what a PDF's JavaScript asked for (app.alert(), doc.print(),
// app.launchURL(), doc.mailDoc(), app.execMenuItem()). Shared by both apps.

struct MainWindow;

void PdfScriptEventsInit();
// a document was shown in win: show the events its scripts raised while loading
void PdfScriptEventsDocShown(MainWindow* win);
// for tests: a "pdfScriptEvents shown=N ..." line
TempStr PdfScriptEventsStateTemp();

// implemented by each app. onAnswer gets true for OK / Yes. The box is not
// modal for ng, so onAnswer may run later.
void PdfScriptMsgBox(MainWindow* win, Str msg, Str caption, bool askYesNo, const Func1<bool>& onAnswer);
void PdfScriptRunCommand(MainWindow* win, int cmdId);
