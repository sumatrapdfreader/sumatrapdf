/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

struct MainWindow;

enum class TextViewKind {
    Closed,
    Generic,
    SelectedText,
    RenderQueue,
    Cache
};

// A top-level window with a read-only, scrollable multi-line text editor.
void ShowTextInWindow(MainWindow* win, Str title, Str text, const TextWindowOption* option = nullptr,
                      TextViewKind kind = TextViewKind::Generic);
void SetTextViewWindowText(Str text);
bool IsTextViewWindowVisible(TextViewKind kind);
void CloseTextViewWindow();
