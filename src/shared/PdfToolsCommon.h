/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// --- shared by PdfToolsCommon.cpp and each app's PdfTools.cpp ---

char* PdfToolPasswordTemp(MainWindow* win, Str srcPath);
TempStr PdfToolInputTemp(EngineBase* engine, Str srcPath, TempStr* tmpPath);
bool ParseDeletePages(Str s, int pageCount, Vec<int>& pagesToDelete);
struct PdfLabelRange;
Str ParseLabelRange(PdfLabelRange&, int pageCount, Str pages, Str start, bool singleToEnd);
struct PdfReplacement;
struct PdfSheetLayout;
bool ParsePdfPageOrder(Str s, int pageCount, Vec<int>& pages);
bool ParsePdfLayoutSize(Str value, bool landscape, SizeF& size);
bool SetPdfSheetGrid(PdfSheetLayout&, bool booklet, int perSheet);
void PdfSheetCells(const PdfSheetLayout&, const Vec<int>& pages, bool booklet, bool column, bool rtl, Vec<int>& cells);
void PlanPdfReplacements(EngineBase* base, EngineBase* revised, bool byIndex, bool append, Vec<PdfReplacement>& plan);
bool PageRangeOk(Str s, int pageCount, bool isExtract, Vec<int>& pages);
TempStr PageRangeCountTemp(Str s, int pageCount, bool isExtract);
TempStr PageCountTextTemp(int nPages, int pageCount);
TempStr PageRangeHintTemp();

enum class BookmarkCase {
    Title,
    Sentence
};
TempStr BookmarkNameCaseTemp(Str name, BookmarkCase mode);

// Select by one-based grid position, including dimmed thumbnails. Return the
// first selected index, or -1 and leave the selection alone on invalid input.
template <typename T>
int SelectMergeRange(Vec<T>& items, Str range) {
    Vec<int> positions;
    if (!ParseDeletePages(range, len(items), positions)) {
        return -1;
    }
    int next = 0;
    for (int i = 0; i < len(items); i++) {
        bool selected = next < len(positions) && positions[next] == i + 1;
        items[i].selected = selected;
        next += selected ? 1 : 0;
    }
    return positions[0] - 1;
}

enum class MergeSavePages {
    Included,
    Selected
};

enum class MergeHistoryStep {
    Undo,
    Redo
};

template <typename Page>
struct MergeEditState {
    Vec<Page> pages;
    int focusIdx;
    int anchorIdx;
};

// Keep page metadata, including selection, independently of the thumbnail cache.
template <typename Page>
struct MergeEditHistory {
    using State = MergeEditState<Page>;
    Vec<State*> undo;
    Vec<State*> redo;

    MergeEditHistory() = default;
    MergeEditHistory(const MergeEditHistory&) = delete;
    MergeEditHistory& operator=(const MergeEditHistory&) = delete;
    ~MergeEditHistory() { Reset(); }

    static void Clear(Vec<State*>& stack) {
        for (auto* state : stack) {
            delete state;
        }
        VecClear(stack);
    }

    void Reset() {
        Clear(undo);
        Clear(redo);
    }

    bool CanStep(MergeHistoryStep step) const { return len(step == MergeHistoryStep::Undo ? undo : redo) > 0; }

    void Record(State& before, const Vec<Page>& after) {
        if (len(before.pages) == len(after)) {
            int i = 0;
            while (i < len(after) && before.pages[i].SamePage(after[i])) {
                i++;
            }
            if (i == len(after)) {
                return;
            }
        }
        Clear(redo);
        Push(undo, before.pages, before.focusIdx, before.anchorIdx);
    }

    bool Step(MergeHistoryStep step, Vec<Page>& pages, int& focusIdx, int& anchorIdx) {
        auto& from = step == MergeHistoryStep::Undo ? undo : redo;
        auto& to = step == MergeHistoryStep::Undo ? redo : undo;
        if (len(from) == 0) {
            return false;
        }
        State* state = VecPop(from);
        Push(to, pages, focusIdx, anchorIdx);
        VecTransferAppend(pages, state->pages);
        focusIdx = state->focusIdx;
        anchorIdx = state->anchorIdx;
        delete state;
        return true;
    }

  private:
    static void Push(Vec<State*>& stack, Vec<Page>& pages, int focusIdx, int anchorIdx) {
        constexpr int kMaxMergeEdits = 64;
        if (len(stack) == kMaxMergeEdits) {
            delete VecPopAt(stack, 0);
        }
        auto* state = new State{Vec<Page>{}, focusIdx, anchorIdx};
        VecTransferAppend(state->pages, pages);
        VecAppend(stack, state);
    }
};

template <typename Page>
void MergeSourceIndices(const Vec<Page>& pages, int sourceCount, Vec<int>& indices) {
    Vec<u8> used;
    VecAppendBlanks(used, sourceCount);
    for (const Page& page : pages) {
        used[page.SourceIndex()] = 1;
    }
    for (int i = 0; i < sourceCount; i++) {
        if (used[i]) {
            VecAppend(indices, i);
        }
    }
}

// the tool dialogs' layout, in dips: the lines the user types in, then the
// files, then the footer, hairlines between them, as the palette draws
constexpr int kToolDlgMinDx = 520;
constexpr int kToolDlgPadDx = 16;
constexpr int kToolDlgLabelDx = 64;
constexpr int kToolDlgGapDx = 10;
constexpr int kToolDlgLineDy = 44;
constexpr int kToolDlgRowDy = 30;
constexpr int kToolDlgFilesPadDy = 8;
constexpr int kToolDlgFootPadDy = 10;
constexpr int kToolDlgComboDx = 84;
// Compress PDF's Pictures drop-down: its labels are longer
constexpr int kCompressQualityDx = 220;
constexpr int kToolDlgQueryFontPx = 15;
constexpr int kToolDlgTextFontPx = 13;
constexpr int kToolDlgMetaFontPx = 12;
// the meta text, lighter still, while what it describes is not usable
constexpr int kToolDlgFaintShift = 25;
TempStr BuildKeepPagesRangeTemp(int pageCount, const Vec<int>& pagesToDelete);
TempStr FormatPageRangeTemp(const Vec<int>& pages);
bool KeepOnlyPagesWithAnnotations(EngineBase* engine, Vec<int>& pages);
TempStr DefaultPdfDestPathTemp(Str srcPath);
bool ExtractPagesToNewPdf(WindowTab* tab, const Vec<int>& pages, Str destPath);
bool ConvertImageCollectionToPdf(EngineBase* engine, Str destPath);
Str ImagesToPdfFilter();
TempStr ImagesToPdfDestTemp(Str firstImage);
TempStr MakePdfFromImagesTemp(const StrVec& paths, Str dest);
TempStr AnnotationsExportDestTemp(Str docPath);
TempStr ExportAnnotationsTemp(WindowTab*, Str dest);

// Add Watermark / Add Page Numbers (and `cli watermark`, `cli number`)
struct PdfStamp;
constexpr float kWatermarkOpacity = 0.25f;
constexpr u8 kWatermarkGray = 0x80;
constexpr float kPageNumberSize = 10;
constexpr float kPageNumberMargin = 30;
void PageStamps(const Vec<int>& pages, const PdfStamp& tmpl, Str format, int start, Vec<PdfStamp>& out);
// the Position drop-down of Add Page Numbers, and the stamps the dialogs make
void PageNumberPositionLabels(StrVec& out);
void DialogStamps(bool watermark, Str text, const Vec<int>& pages, int positionIdx, Vec<PdfStamp>& out);
bool StampPdfToFile(EngineBase* engine, const Vec<PdfStamp>& stamps, Str destPath, Str* errOut);
// Compress PDF's Pictures drop-down (and `cli compress --quality`): Same keeps
// the pictures, Balanced and Smallest scale them down and save them as JPEG
enum class PdfCompressQuality {
    Same,
    Balanced,
    Smallest,
};
struct PdfSizeBreakdown;
void PdfSizeLines(const PdfSizeBreakdown&, StrVec& lines);
void PdfCompressQualityLabels(StrVec& out);
bool PdfCompressQualityFromName(Str name, PdfCompressQuality& out);
void AppendPdfCompressArgs(Vec<char*>& argv, PdfCompressQuality quality);
constexpr int kConvertPdfToImagesDpi = 150;
constexpr int kSaveSelectionDefaultDpi = 300;
float SaveSelectionZoom(EngineBase* engine, float dpi);
bool SaveSelectionSizeOk(int w, int h);
bool EstimateSelectionPx(RectF rect, float zoom, int& w, int& h);
// PNG / JPEG / BMP / GIF, same core formats as the Save Image dialog
struct ConvertImageFormat {
    Str label;
    Str ext; // including the dot, e.g. ".png"
};
constexpr int kConvertImageFormatCount = 4;
extern const ConvertImageFormat kConvertImageFormats[kConvertImageFormatCount];
int ConvertImageFormatIdxFromPath(Str path);
bool IsSupportedConvertImageExt(Str path);
bool PathHasPagePlaceholder(Str path);
TempStr EnsurePagePlaceholderTemp(Str path, bool multiPage);
TempStr WithDefaultImageExtTemp(Str path);
int CountExistingImages(Str templatePath, const Vec<int>& pages);
TempStr UniqueImagesTemplateTemp(Str templatePath, const Vec<int>& pages);
TempStr ExistingImagesTextTemp(int nExisting);
bool PagesFitDpi(EngineBase* engine, const Vec<int>& pages, int dpi);
int ConvertPagesToImages(EngineBase* engine, int rotation, Str templatePath, const Vec<int>& pages, int dpi,
                         Str* firstPathOwnedOut, const Func1<int>& onProgress = {});
void CollectAllPages(int pageCount, Vec<int>& pages);
Pixmap* RenderSelectionPixmap(EngineBase* engine, int rotation, int pageNo, RectF rect, float dpi);
bool WriteSelectionPixmap(Pixmap* px, Str destPath);

// implemented by each app
bool SavePixmapAsImageFile(Pixmap* px, Str path);
void ShowPdfPageRangeDialog(MainWindow* win, bool isExtract);

bool ExtractTextViaEngine(WindowTab* tab, Str destPath, Str pages);

struct SaveSelImgWork {
    Pixmap* px = nullptr;
    Str destPath;
    // orig drops its notification by canvas
    HWND hwndCanvas = nullptr;
    MainWindow* win = nullptr;
    bool ok = false;
};
void StartSaveSelImg(SaveSelImgWork* d);
void WaitForSaveSelImg();
// implemented by each app
void FinishSaveSelImg(SaveSelImgWork* d);

constexpr int kMaxImageDpi = 9600;

static const int kImageDpiChoices[] = {72, 96, 150, 300, 600, 1200};

// Convert EPUB to PDF: the page sizes (points) and font sizes it offers.
// A5 and 11 pt are mupdf's ebook layout defaults
struct EbookPdfPageSize {
    Str label;
    float dx;
    float dy;
};
static const EbookPdfPageSize kEbookPdfPageSizes[] = {
    {StrL("A5"), 420, 595},
    {StrL("A4"), 595, 842},
    {StrL("A6"), 298, 420},
    {StrL("Letter"), 612, 792},
};
static const int kEbookPdfFontSizes[] = {8, 9, 10, 11, 12, 14, 16, 18, 20, 24};
constexpr int kEbookPdfDefaultFontSize = 11;
constexpr int kEbookPdfMaxFontSize = 72;
int EbookPdfFontSizeFromText(Str s);

// rectangular selection → PNG / JPEG / BMP at a chosen DPI, independent of
// the current zoom (issue #6127)
extern Kind kNotifSaveSelectionAsImage;

// entry points of the mupdf command line tools we link in
extern "C" int pdfbake_main(int argc, char** argv);
extern "C" int pdfclean_main(int argc, char** argv);
extern "C" int muconvert_main(int argc, char** argv);
extern "C" void fz_set_optind(int val);

using PdfToolMain = int (*)(int, char**);
int RunPdfToolMain(PdfToolMain toolMain, int argc, char** argv);

// what a dialog does once its tool succeeded
enum class PdfToolDone {
    LoadDest,
    PrintDest,
    ShowDest,
    KeepOpen,
    // reloads destPath where it's open, else loads it (Merge)
    ReloadDest,
};

// how a dialog reports its tool's failure
enum class PdfToolFail {
    MessageBox,
    Notification,
};

// a mutool command (or, overriding Run(), other work) a tool dialog runs on a thread
struct PdfToolJob {
    virtual ~PdfToolJob() = default;
    virtual int Run();
    i64 compressionInputBytes = 0; // includes any unsaved edits in the temporary input
    Str CompressionWarning() const;
    // pages done and to do, for a dialog that shows progress
    AtomicInt nDone = 0;
    AtomicInt cancelled = 0;
    bool canCancel = false;
    int nTotal = 0;
    // called instead of FinishPdfToolJob, for an owner that isn't a tool dialog
    Func1<PdfToolJob*> onFinish;
    PdfToolMain toolMain = nullptr;
    StrVec args;
    Str tmpPath;   // owned; a copy of the input, deleted after the run
    Str destPath;  // owned
    Str logName;   // owned
    Str failMsg;   // owned
    Str failTitle; // owned
    PdfToolDone done = PdfToolDone::LoadDest;
    PdfToolFail fail = PdfToolFail::MessageBox;
    int res = -1;
    // the dialog; the app clears it when the dialog goes away first
    void* owner = nullptr;
};
PdfToolJob* NewPdfToolJob(PdfToolMain toolMain, Str logName, Str destPath, Str failMsg, Str failTitle);
void SetPdfToolJobArgs(PdfToolJob* job, char** argv, int argc, Str tmpPath);
void StartPdfToolJob(PdfToolJob* job);
void FreePdfToolJob(PdfToolJob* job);
int RunPdfToolJobNow(PdfToolJob* job);
Str DocumentExportTitleKey(int cmdId);
Str DocumentExportTitle(int cmdId);
Str DocumentExportExt(int cmdId);
TempStr DocumentExportHintTemp(int cmdId, Str dest);
bool DocumentExportPathOk(int cmdId, Str dest);
PdfToolJob* NewOfficeExportJob(WindowTab*, int cmdId, const Vec<int>& pages, Str dest);
PdfToolJob* NewStampJob(EngineBase* engine, bool watermark, Str text, const Vec<int>& pages, int posIdx, Str destPath);
struct PdfPageAdjustment;
struct DisplayModel;
constexpr int kPdfAdjustPreviewSize = 220;
bool ParsePdfAdjustAngle(Str text, float& angle);
int PdfAdjustmentQuarter(PdfPageAdjustment);
float RotatePdfAngle(float angle, int degrees);
// what makes the pages look like the rotated / mirrored view; nothing if it's neither
PdfPageAdjustment PdfAdjustmentFromView(DisplayModel* dm);
// the pages Adjust PDF Pages starts with: all when it starts from the view
TempStr PdfAdjustPagesTemp(PdfPageAdjustment fromView, int currentPage, int pageCount);
void PdfAdjustFlipLabels(StrVec& items);
void PdfAdjustCornerLabels(StrVec& items);
float DetectPdfPageSkew(EngineBase* engine, int pageNo);
PdfToolJob* NewPdfAdjustJob(EngineBase*, const Vec<int>& pages, PdfPageAdjustment, Str destPath);

// Both apps build the same rows. Text is borrowed from the controls for
// validation only. A background job owns everything it needs after that.
struct PdfLayoutField {
    Str labelKey;
    Str text;
    Str noteKey;
    StrVec choices; // untranslated keys, except user-defined preset names
    int sel = 0;
};

struct PdfLayoutJob;
struct PdfLayoutForm {
    int cmdId = 0;
    PdfLayoutField pages, paper, orientation, count, order, rotation, margin, gap;
    PdfLayoutField left, top, right, bottom, fit, revised, match, unmatched;
    PdfLayoutField labelStyle, prefix, start, following;
    PdfLayoutField query, replacement, matchMode, scope;
    Str report, lastQuery, lastRange;
    int selectedMatch = -1;
    bool matchPreviewed = false;
    bool noPresets = false;
    int lastMode = -1;
    int presetCommand = 0;
    bool done = false;
    ~PdfLayoutForm();
    Str NoteTemp(const PdfLayoutField*) const;
    void ChoiceLabels(const PdfLayoutField*, StrVec&) const;
    bool IsSearch() const;
    bool InPlace() const;
    Str ActionText() const;
    void RunInPlace(WindowTab*, bool findNext = false);
    Str preview;
    PdfLayoutField headerFooter[6], fontSize;
    PdfLayoutField posterSize, overlap, marks, output;
    EngineBase* posterEngine = nullptr;
    PdfLayoutField* rows[9]{};
    int n = 0;
    bool encrypted = false;

    void Init(int cmd, WindowTab*, int currentPage);
    Str Hint() const;
    Str Validate(int pageCount, Str src, Str dest, PdfLayoutJob* save = nullptr);
    PdfToolJob* NewJob(EngineBase*, Str src, Str dest);

  private:
    void Add(PdfLayoutField&, Str label, Str text = {}, Str note = {});
};
Str PdfLayoutTitleKey(int cmdId);
Str PdfLayoutTitle(int cmdId);

enum class OcrBackend;
struct OcrEngine;
TempStr ConfigureOcr(OcrBackend backend, Str language, OcrEngine& ocr);
bool PdfOcrLanguageOk(Str language);
Str DefaultOcrLanguage();
void SetDefaultOcrLanguage(Str language);
void ListOcrLanguages(StrVec& codes, StrVec& labels);
Str SelectedOcrEngine();
void SetOcrEngine(Str code);
void ListOcrEngines(StrVec& codes, StrVec& labels);
void StartOcrDiscovery();
void StopOcrDiscovery();
TempStr OcrLanguageSetupTemp(Str requestedLanguage);
TempStr PdfOcrDataDirTemp(Str language);
enum class PdfOcrText;
PdfToolJob* NewPdfOcrJob(EngineBase*, const Vec<int>& pages, Str language, PdfOcrText, Str destPath);
PdfToolJob* NewOcrTextJob(WindowTab*, Str range, Str destPath);
PdfToolJob* NewImagesJob(EngineBase* engine, int rotation, Str templatePath, const Vec<int>& pages, int dpi);
PdfToolJob* NewEpubToPdfJob(Str srcPath, Str destPath, const EbookPdfPageSize& ps, int fontSize);
PdfToolJob* NewCajToPdfJob(Str srcPath, Str destPath);
PdfToolJob* NewConvertToPdfJob(EngineBase* engine, Str destPath);
struct PdfMergeSource;
struct PdfMergePage;
PdfToolJob* NewMergeJob(const Vec<PdfMergeSource>& srcs, const Vec<PdfMergePage>& pages, Str srcCopy, Str destPath);
// implemented by each app
void FinishPdfToolJob(PdfToolJob* job);
void PdfToolJobProgress(PdfToolJob* job);
