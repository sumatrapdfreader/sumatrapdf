/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct MainWindow;
struct DisplayModel;
struct Pixmap;

struct CompareMark {
    Rect rect;
    Color color;
    bool current;
};

struct ComparePaint {
    Vec<CompareMark> marks;
    Pixmap* overlay = nullptr; // borrowed from the comparison
    Rect bounds;
};

bool CanCompareCommand(MainWindow*, int cmdId);
void CompareCommand(MainWindow*, int cmdId);
void EndComparison(DisplayModel*);
bool ShowingRevisionOverlay(MainWindow*);
void SyncComparison(DisplayModel*);
void GetComparisonPaint(MainWindow*, DisplayModel*, ComparePaint&);
bool AlignComparisonClick(MainWindow*, DisplayModel*, Point);
void PromptComparePdf(MainWindow*);
void CompareWithPdfPath(MainWindow*, Str filePath);
void PromptSaveOverlay(MainWindow*);
void SaveComparisonOverlay(MainWindow*, Str path);
TempStr ComparisonStatusTemp(MainWindow*);
