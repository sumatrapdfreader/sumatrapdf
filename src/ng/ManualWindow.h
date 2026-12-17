/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

namespace gpui {
struct Ctx;
struct El;
} // namespace gpui

struct MainWindow;

// ng: what F1 opens. orig shows the manual as web pages in its
// SimpleBrowserWindow; here its Markdown is drawn with gpui elements, with the
// same Back / Forward / url row, sidebar, search and theme switch. Where the
// platform can have a second window (gui/ToolWindow.h) it is one; elsewhere it
// is an overlay inside the main window.

// page is "Name.html", with an optional #heading; host, a literal, goes before
// it in the url that is shown. pos is the window rectangle
// in screen pixels. False when the program has no manual in it
bool ManualWindowShow(MainWindow* win, Str host, Str page, Rect pos, void (*onPosChanged)(Rect outer));
void ManualWindowClose();
// `win` is closing: the overlay or the window goes with it
void ManualWindowCloseFor(MainWindow* win);
// the overlay in the frame
bool IsManualOverlayVisible();
// the overlay, or the window of its own
bool IsManualWindowOpen();
// a key for the overlay; true when taken
bool ManualOverlayOnKey(int vk, bool ctrl, bool shift, bool alt);
gpui::El* ManualOverlayBuild(MainWindow* win, gpui::Ctx* cx);
