/* Copyright 2024 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct MainWindow;
struct FindWindowWnd;
struct DropDown;

FindWindowWnd* CreateFindWindow(MainWindow* win);
HWND FindSidebarHwnd(MainWindow* win);
void DeleteFindWindow(MainWindow* win);
void SetTabFindWindowInputs(MainWindow* win, Str text, Str pages);
void ShowFindWindow(MainWindow* win, bool focus = true);
void HideFindWindow(MainWindow* win, bool switchingTab = false);
bool IsFindWindowVisible(MainWindow* win);
void FindWindowSetStatus(MainWindow* win, Str s, int totalHits = -1);
void FindWindowSetMatchCaseChecked(MainWindow* win, bool checked);
void FindWindowSetMatchWholeWordChecked(MainWindow* win, bool checked);
void FindWindowSetWildcardsChecked(MainWindow* win, bool checked);
void FindWindowRefreshResults(MainWindow* win, bool allowNavigation = true);
bool FindWindowLanguageMatches(MainWindow* win);
void FindWindowLanguageChanged(MainWindow* win);
void FindWindowUpdatePagesLabel(MainWindow* win);
void FindWindowSaveSelectedMatch(MainWindow* win);
void UpdateFindWindowTheme(MainWindow* win);
int FindWindowFontHeight(MainWindow* win);
void FindWindowSyncHistory(MainWindow* win);

TempStr FindResultPageColumnClipResultTemp(int* exitCodeOut = nullptr);
TempStr FindResultsOrderResultTemp(Str term, int startPage, int* exitCodeOut = nullptr);
TempStr FindWindowContentsResultTemp(int* exitCodeOut = nullptr);

TempStr AppendCmdAccel(Str base, int cmd);
void FindHistoryCommitted(MainWindow* win, DropDown* edit, bool suppressed);
void FindTextChanged(MainWindow* win, bool suppressed);
