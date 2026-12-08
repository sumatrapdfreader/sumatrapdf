/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

namespace gpui {
struct Ctx;
struct El;
} // namespace gpui

struct MainWindow;
struct WindowTab;

enum class TranslateEngine {
    Default = 0,
    Google,
    DeepL,
    Grok,
    Claude,
    Codex,
    AntiGravity,
    CustomAI,
};

void ShowSelectionTranslateDialog(WindowTab* tab, TranslateEngine engine);

// CmdTranslateSelectionPopup (Alt+T): the translation of the selection in a
// small tip next to it. Google and DeepL translate in a browser, so with
// them it opens the Translate dialog instead.
void ShowTranslateTip(WindowTab* tab);
void CloseTranslateTip();
bool IsTranslateTipVisible();
// what the tip shows; Ctrl+C copies it while the tip is up
Str TranslateTipText();
// a key pressed while the tip is up closes it, except a modifier and Ctrl+C.
// Returns true for Esc, which only closes the tip.
bool TranslateTipOnKey(int vk, bool isCtrl);
// the tip to draw in `win`: its text and the selection it belongs to, in canvas coordinates
bool TranslateTipFor(MainWindow* win, Str& text, Rect& anchor);
// implemented by each app: show or update the tip of `win`, or hide it
void TranslateTipShowUI(MainWindow* win);
void TranslateTipHideUI(MainWindow* win);
// for tests: the text the tip of `win` shows, or empty
TempStr TranslateTipUITextTemp(MainWindow* win);
#if OS_WIN && !defined(SUMATRA_NG)
bool TranslateTipPreTranslate(const MSG& msg);
#endif
bool IsSelectionTranslateDialogVisible();
// the dialog is up, in ng also as a tool window
bool IsSelectionTranslateDialogOpen();
bool SelectionTranslateOnEnter();
void CloseSelectionTranslateDialog();
gpui::El* SelectionTranslateDialogBuild(MainWindow* win, gpui::Ctx* cx);
TempStr SelectionTranslateResultTemp(int backend, Str srcLang, Str dstLang, Str text, int* exitCode);
