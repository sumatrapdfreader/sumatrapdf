/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

enum class PaperFormat {
    Other,
    A2,
    A3,
    A4,
    A5,
    A6,
    Letter,
    Legal,
    Tabloid,
    Statement
};
PaperFormat GetPaperFormatFromSizeApprox(SizeF size);

#if OS_WIN
struct Printer {
    Str name;
    Str output;
    Str docName;
    DEVMODEW* devMode = nullptr;

    // number of paper sizes supported by the printer
    int nPaperSizes = 0;
    // papers[i] is DMPAPER_LETTER etc.
    WORD* papers = nullptr;      // DC_PAPERS
    StrVec paperNames;           // DC_PAPERNAMES
    POINT* paperSizes = nullptr; // DC_PAPERSIZE

    int nBins = 0;
    WORD* bins = nullptr; // DC_BINS
    StrVec binNames;      // DC_BINNAMES

    Printer() = default;
    ~Printer();
    void SetDevMode(DEVMODEW*);
};

Printer* NewPrinter(Str name);
#endif

void GetPrintersInfo(str::Builder& out);

class EngineBase;
struct MainWindow;
struct Print_Advanced_Data;
enum class PrintAlignAdv;

struct PrintPageLayout {
    float zoom = 1.f;
    int rotation = 0;
    Point offset;
    Rect stretch;
    bool isStretch = false;
};

#if OS_WIN
// where a page lands on the paper: shared by the GDI and the WinRT print paths
// so both place the content identically
PrintPageLayout CalculatePrintPageLayout(EngineBase& engine, int pageNo, const Print_Advanced_Data& advanced,
                                         Size paperSize, Rect printable, float dpiX, float dpiY, bool printPortrait,
                                         Str printerName);

// the offset, from the printable area, of a page scaled to pageSize. content is
// the part of it that has to stay in the printable area. All in device pixels
Point PlacePrintedPage(const Print_Advanced_Data& advanced, Size paperSize, Rect printable, SizeF pageSize,
                       RectF content);

// "center", "top", "topleft" (PrinterDefaults.PageAlign, align= in -print-settings)
bool ParsePrintAlign(Str s, PrintAlignAdv* alignOut);

// PrinterDefaults' PrintDpi, AutoRotate and PageAlign: where every print path starts
void SetPrintAdvancedDefaults(Print_Advanced_Data* advanced);

// the advanced print page: dialog procedure shared, template per app
struct _PROPSHEETPAGEW;
// implemented by each app
void PrintAdvancedInitDlg(HWND hDlg);
void PrintAdvancedSetPage(struct _PROPSHEETPAGEW* psp);
#endif

// result of command-line printing; the numeric values double as the process
// exit code so an automated caller can tell why printing failed (issue #3478)
enum class PrintResult {
    Ok = 0,
    Failed = 1,             // generic / unspecified failure (reserved)
    CannotLoadFile = 2,     // couldn't open the file or unsupported format
    PrintingNotAllowed = 3, // the document doesn't allow printing
    PrinterNotFound = 4,    // the named (or default) printer doesn't exist
    PrintFailed = 5,        // the printer driver / device failed
    NoPermission = 6,       // printing is disabled by restriction policy
};

PrintResult PrintFile(Str fileName, Str printerName = {}, bool displayErrors = true, Str settings = {});
PrintResult PrintFile2(EngineBase* engine, Str printerName = {}, bool displayErrors = true, Str settings = {});
// Auto: the Windows 11 dialog where available. Classic: always the modal PrintDlgEx
enum class PrintUI {
    Auto,
    Classic
};

// selectionByDefault: open the dialog with "Selection" chosen (needs a rectangular selection)
void PrintCurrentFile(MainWindow* win, bool waitForCompletion = false, bool selectionByDefault = false,
                      PrintUI ui = PrintUI::Auto);
void AbortPrinting(MainWindow* win);
