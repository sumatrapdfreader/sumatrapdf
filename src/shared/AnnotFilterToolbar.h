/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

namespace gpui {
struct Ctx;
struct El;
} // namespace gpui

struct MainWindow;
struct WindowTab;

void DeleteAnnotFilterToolbar(MainWindow*);
void UpdateAnnotFilterToolbar(MainWindow*);
#if !defined(SUMATRA_NG)
void AnnotFilterLanguageChanged(MainWindow*);
void FinishAnnotFilterEdit(MainWindow*);
#endif
void RefreshAnnotFilterAnnotations(MainWindow*);
// the page being read changed: AnnotationsWindowFollowPage scrolls the list
void AnnotFilterPageChanged(MainWindow*);
void ClearAnnotFilterAnnotations(MainWindow*);
void AnnotFilterTabChanged(MainWindow*);
void ToggleFloatingAnnotList(MainWindow*);
void StartAutoOpenAnnotList(WindowTab*);
void MaybeAutoOpenAnnotList(WindowTab*);
bool IsFloatingAnnotListVisible(MainWindow*);
void ApplyAnnotFilterText(MainWindow* win, Str text);
void PaintAnnotFilterWindow(MainWindow* win);
bool AnnotFilterOnKeyDown(MainWindow*, int vk, bool ctrl, bool shift, bool alt);
void AnnotFilterOnMouseDown(MainWindow*, float x, float y);
bool AnnotFilterOnEscape(MainWindow*);
void AnnotFilterTestAction(MainWindow*, Str action, int arg, int mods);
void ToggleAnnotFilterNote(MainWindow*);
void ToggleAnnotFilterExpanded(MainWindow*);
void ToggleAnnotFilterFollow(MainWindow*);
void AnnotFilterStartFieldEdit(MainWindow*, int field);
void AnnotFilterTick(MainWindow*, int elapsedMs);
gpui::El* AnnotFilterListBuild(MainWindow*, gpui::Ctx*);
TempStr AnnotFilterToolbarStateTemp(MainWindow*);
