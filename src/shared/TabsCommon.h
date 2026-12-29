/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// --- shared by TabsCommon.cpp and each app's Tabs.cpp ---

void CloseWindowIfNoDocuments(MainWindow* win);

// Moving a document can destroy the source tab before its replacement exists.
struct MigratingTabFind {
    AutoDelete<TabFindState> saved;
    WindowTab::FindMode mode;
    Rect pos;
    StrVec history;

    MigratingTabFind(WindowTab* tab, EngineBase* retainedEngine);
    void AttachTo(WindowTab* tab);
};
