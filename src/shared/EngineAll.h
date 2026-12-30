/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

enum class FileType : u8;
struct Annotation;
enum class AnnotationType;
struct PasswordUI;
struct FileArgs;
struct AnnotCreateArgs;
struct PropValue;
struct djvu_text_zone;
namespace file {
struct CopyProgress;
}

bool IsEngineDjVuSupportedFileType(FileType kind);
EngineBase* CreateEngineDjvuDecFromFile(Str path);
EngineBase* CreateEngineDjvuDecFromData(Str data);
int EngineDjvuDecPageDpi(EngineBase* engine, int pageNo);
PageText DjvuZonesToPageText(djvu_text_zone* root, float dpiF);
extern bool gMemoryMapLargeFiles;

EngineBase* CreateEngineEpubFromFile(Str fileName);
EngineBase* CreateEngineEpubFromData(Str data);
EngineBase* CreateEngineFb2FromFile(Str fileName);
EngineBase* CreateEngineFb2FromData(Str data);
EngineBase* CreateEngineMobiFromFile(Str fileName);
EngineBase* CreateEngineMobiFromData(Str data);
Str ExtractPdfFromPrintReplicaFile(Str path);
Str ExtractPdfFromPrintReplicaData(Str data);
EngineBase* CreateEnginePdbFromFile(Str fileName);
EngineBase* CreateEngineChmFromFile(Str fileName);
EngineBase* CreateEngineHtmlFromFile(Str fileName);

void SetDefaultEbookFont(Str name, float size);
void SetDefaultChmFont(Str name);
struct WebDocStyle {
    Str fontName;
    float fontSize = 0;
    float lineSpacing = 0;
    int maxContentWidth = 0;
    bool preserveLineBreaks = false;
};
void SetWebDocStyles(WebDocStyle markdown, WebDocStyle html);
WebDocStyle GetWebDocStyle(FileType kind);
TempStr WebDocMetricsCssTemp(const WebDocStyle&, float fontSizePt);
// Reject characters that would break out of a quoted CSS font-family value.
inline bool IsSafeEbookFontName(Str name) {
    if (len(name) == 0) {
        return false;
    }
    for (int i = 0; i < len(name); i++) {
        unsigned char c = (unsigned char)name.s[i];
        if (c < 32 || c == '"' || c == '\'' || c == ';' || c == '{' || c == '}' || c == '\\') {
            return false;
        }
    }
    return true;
}
// Drop one matching pair of wrapping ' or " quotes, then check IsSafeEbookFontName.
inline Str EbookFontNameFromSetting(Str name) {
    int n = len(name);
    if (n >= 2) {
        char q = name.s[0];
        if ((q == '"' || q == '\'') && name.s[n - 1] == q) {
            name = Str(name.s + 1, n - 2);
        }
    }
    if (!IsSafeEbookFontName(name)) {
        return {};
    }
    return name;
}
void EngineEbookCleanup();

// the ebook font this reflowable document asked for and we couldn't load, so
// the text came out in the default font; null if that didn't happen (#4600)
Str EngineEbookFontUnavailable(EngineBase* engine);

// the user CSS generated from ebook settings (font family + line height), so
// the Ebook Settings dialog can show exactly what the engine will apply
TempStr EbookGeneratedCssTemp(Str fontName, const Vec<float>* margin, float lineSpacing, int displayDPI);

/* EngineImages.cpp */

// how many leading bytes of an image file are enough, in practice, to parse the
// image size out of its header (JPEG SOF can sit past EXIF / ICC segments)
constexpr int kImageSizeFromDataPartialSize = 64 * 1024;

bool IsEngineImageSupportedFileType(FileType);
EngineBase* CreateEngineImageFromFile(Str path);
EngineBase* CreateEngineImageFromData(Str data);

bool IsEngineImageDirSupportedFile(Str fileName, bool sniff = false);
EngineBase* CreateEngineImageDirFromFile(Str fileName);

bool IsEngineCbxSupportedFileType(FileType kind);
EngineBase* CreateEngineCbxFromFile(Str path, PasswordUI* pwdUI = nullptr, FileType hintType = FileType::Unknown,
                                    Str realPath = {});
EngineBase* CreateEngineCbxFromData(Str data);
bool EngineCbxHasComicInfoToc(EngineBase*);
void WaitForCbxPrefetches();

bool IsEngineImages(EngineBase*);
void EngineImagesGetImageProperties(EngineBase*, int pageNo, Vec<PropValue>& propsOut);
bool EngineImagesGetPageFileInfo(EngineBase*, int pageNo, TempStr* nameOut, i64* sizeOut);
// Non-owning raw image bytes for a page (valid until engine is destroyed). Empty if
// not an image-collection engine or the page has no extractable file data.
Str EngineImagesGetImageData(EngineBase*, int pageNo);
TempStr EngineImagesGetPageFilePathTemp(EngineBase*, int pageNo);

/* EngineMupdf.cpp */

using ShowErrorCb = Func1<Str>;

bool IsEngineMupdfSupportedFileType(FileType);
int EngineMupdfCount();
EngineBase* CreateEngineMupdfFromFile(Str path, FileType kind, int displayDPI, PasswordUI* pwdUI = nullptr);

// an engine that converts its document to a PDF file and renders that (CAJ, DVI)
class EngineCachedPdf : public EnginePdfProxy {
  public:
    EngineBase* Clone() override;
    bool SaveFileAs(Str dstPath) override;

  protected:
    Str cachedPdf;

    ~EngineCachedPdf() override;
    virtual EngineCachedPdf* NewEmpty() = 0;
    bool OpenCachedPdf(Str pdfPath);
};
EngineBase* CreateEngineMupdfFromData(Str data, Str nameHint, PasswordUI* pwdUI);
EngineBase* CreateOfficePreview(Str pdf, Str sourcePath);
bool CanConvertOfficeDocuments();
#if OS_WIN
Str ConvertOfficeToPdf(Str path, FileType kind);
#endif
Str LoadEmbeddedPDFFile(Str path);
TempStr ParseEmbeddedStreamNumber(Str path, int* streamNoOut);
Annotation* EngineMupdfCreateAnnotation(EngineBase*, int pageNo, PointF pos, AnnotCreateArgs* args);
void EngineMupdfGetLoadedAnnotations(EngineBase*, Vec<Annotation*>&);
bool EngineMupdfTryGetLoadedAnnotations(EngineBase*, Vec<Annotation*>&);
bool EngineMupdfAnnotsLoadDone(EngineBase*);
void EngineMupdfStartLoadAllAnnotations(EngineBase*, const Vec<int>& firstPages, const Func0& onProgress);
void EngineMupdfLoadAnnotsForPage(EngineBase*, int pageNo);
void EngineMupdfGetPageAnnotations(EngineBase*, int pageNo, Vec<Annotation*>& annotsOut);
void EngineMupdfCancelLoadAllAnnotations(EngineBase*);
bool EngineMupdfApplyRedactions(EngineBase*, Vec<Annotation*>& deletedOut);
bool EngineMupdfInsertBlankPage(EngineBase*, int afterPage);
int EngineMupdfInsertPdfPages(EngineBase*, int afterPage, Str path, bool* needsPassword);
bool EngineMupdfRotatePage(EngineBase*, int pageNo, int degrees, Vec<Annotation*>& removedOut);
// pages were inserted or rotated, so an undo or redo may change the number or
// size of pages
bool EngineMupdfPageTreeEdited(EngineBase*);
void EngineMupdfBeginOperation(EngineBase*, const char* name);
void EngineMupdfEndOperation(EngineBase*);
enum class UndoDir {
    Undo,
    Redo
};
enum class EngineWait {
    Wait,
    NoWait
};
bool EngineCanUndoRedo(EngineBase*, UndoDir, EngineWait);
bool EngineUndoRedo(EngineBase*, UndoDir, Vec<Annotation*>& removedOut);
void EngineMupdfRefreshModifiedState(EngineBase*);
void EngineMupdfSetEditedAnnot(EngineBase*, Annotation*);
enum class PdfPageFlip {
    None,
    Horizontal,
    Vertical,
    Both
};
struct PdfPageAdjustment {
    float angle = 0;
    PdfPageFlip flip = PdfPageFlip::None;
    bool trimCorners = false;
    bool operator==(const PdfPageAdjustment&) const = default;
};
// a PDF EngineMupdfMergePdfs() reads pages from
struct PdfMergeSource {
    Str path;
    Str password;
};
// page pageNo (1-based) of source src
struct PdfMergePage {
    int src = 0;
    int pageNo = 0;
    // degrees clockwise, on top of the page's own /Rotate
    int rotation = 0;
    PdfPageAdjustment adjustment;
};
bool EngineMupdfMergePdfs(const Vec<PdfMergeSource>& srcs, const Vec<PdfMergePage>& pages, Str destPath);

struct PdfSheetLayout {
    SizeF size;
    int columns = 1;
    int rows = 1;
    float margin = 0;
    float gutter = 0;
    bool autoRotate = false;
    bool poster = false;
    float posterScale = 0; // 0 fits the specified grid, otherwise compute the grid at this scale
    float overlap = 0;
    bool cutMarks = false;
    bool labels = false;
};
struct PdfPosterGrid {
    int columns = 0, rows = 0;
    float scale = 0;
    float stepX = 0, stepY = 0;
    float offsetX = 0, offsetY = 0;
};
bool PdfPosterGridForPage(SizeF page, const PdfSheetLayout& sheet, PdfPosterGrid& grid);
// Cells are in reading order, left to right then top to bottom. Zero leaves a cell blank.
bool EngineMupdfImpose(const PdfMergeSource&, const Vec<int>& cells, const PdfSheetLayout&, Str destPath);

struct PdfPageResize {
    SizeF size; // empty to grow the visible page by the four margins
    float left = 0, top = 0, right = 0, bottom = 0;
    bool center = false;
};
bool EngineMupdfResizePages(EngineBase*, const Vec<int>& pages, const PdfPageResize&, Str destPath);

struct PdfReplacement {
    int basePage = 0; // 1-based, zero appends a page
    int revisedPage = 0;
    Str label;
};
bool EngineMupdfReplacePages(const PdfMergeSource& base, const PdfMergeSource& revised, const Vec<PdfReplacement>&,
                             Str destPath);

bool EngineMupdfIsPdf(EngineBase* engine);

// text drawn on a page of a PDF over its content: a watermark (Diagonal: across
// the middle, rising from the bottom left) or a page number (the others)
enum class PdfStampPos : u8 {
    Diagonal,
    TopLeft,
    TopCenter,
    TopRight,
    BottomLeft,
    BottomCenter,
    BottomRight,
};
struct PdfStamp {
    int pageNo = 0;
    Str text; // UTF-8; beyond WinAnsi it is drawn in system fonts
    PdfStampPos pos = PdfStampPos::Diagonal;
    // points; 0: Diagonal across 60% of the page's diagonal, else 10
    float size = 0;
    u8 r = 0, g = 0, b = 0;
    float opacity = 1;
    // from the page's edges, points
    float margin = 36;
};
// stamps the engine's document in memory (save it with EngineMupdfSaveCopy);
// false with *errOut set if one can't be made
bool EngineMupdfStampText(EngineBase* engine, const Vec<PdfStamp>& stamps, Str* errOut);

// a page's text with its styles and its pictures, in mupdf's reading order,
// for an export (cli markdown). The text is a span per run of one style;
// spans of one line have the same `line`, lines of one block the same `block`.
struct StyledSpan {
    Str text; // owned
    float size = 0;
    bool bold = false;
    bool italic = false;
    bool mono = false;
    int block = 0;
    int line = 0;
    RectF lineBox;
    // the span's characters, spaces aside
    RectF box;
};
struct StyledImage {
    int block = 0;
    RectF box;
    Str png; // owned
};
struct StyledPage {
    RectF mediabox;
    Vec<StyledSpan> spans;
    Vec<StyledImage> images;
    ~StyledPage();
};
enum class StyledImages {
    None,
    Bounds,
    Png
};
// false if the page has no structured text (not a mupdf document, an error)
bool EngineMupdfGetStyledPage(EngineBase* engine, int pageNo, StyledPage& out, StyledImages images = StyledImages::Png);
struct PdfSizeBreakdown {
    i64 total = 0, images = 0, fonts = 0, content = 0, attachments = 0, other = 0;
};
bool EngineMupdfSizeBreakdown(EngineBase*, PdfSizeBreakdown&);
bool EngineMupdfIsEncrypted(EngineBase* engine);
bool EngineMupdfHasRestrictions(EngineBase* engine);
bool EngineMupdfHeadingTocPending(EngineBase* engine);
// IfEnabled: only when the AutoGenerateTOC setting is on; Always: on demand
enum class HeadingTocStart {
    IfEnabled,
    Always
};
void EngineMupdfStartHeadingToc(EngineBase* engine, const Func0& onDone, HeadingTocStart start);
void EngineMupdfCancelHeadingToc(EngineBase* engine);
TempStr EngineMupdfToolPasswordTemp(EngineBase* engine, Str srcPath);
bool EngineMupdfSaveUpdated(EngineBase* engine, Str path, const ShowErrorCb& showErrorFunc);
bool EngineMupdfSetInfo(EngineBase*, Str key, Str value);
// Page numbers are one-based. The prefix is borrowed (temporary on read).
struct PdfLabelRange {
    int first = 1;
    int last = 0; // zero keeps the next existing section boundary
    int start = 1;
    char style = 'D'; // PDF /S, zero for prefix only, '-' to reset
    Str prefix;
    bool restart = false;
};
PdfLabelRange EngineMupdfLabelRangeTemp(EngineBase*, int page);
bool EngineMupdfSetPageLabels(EngineBase*, const PdfLabelRange&);
TempStr PdfPageLabelTemp(const PdfLabelRange&, int page);
void EngineMupdfIncludeCustomPageLabels(EngineBase*);
bool EngineMupdfAddLink(EngineBase*, int pageNo, RectF box, Str uri);
bool EngineMupdfSaveCopy(EngineBase* engine, Str path);
bool EngineMupdfSaveCropped(EngineBase* engine, Str path, const Vec<RectF>& cropBoxes);
Pixmap* RenderPdfAdjustment(EngineBase*, int pageNo, PdfPageAdjustment, int maxSize);
bool SaveAdjustedPdf(EngineBase*, const Vec<int>& pages, PdfPageAdjustment, Str destPath);
enum class PdfOcrResult {
    Saved,
    NoText,
    Cancelled,
    Failed
};
enum class PdfOcrText {
    Keep,
    ReplaceInvisible,
};
struct OcrEngine;
PdfOcrResult SaveSearchablePdf(EngineBase*, const Vec<int>& pages, const OcrEngine&, PdfOcrText, Str destPath,
                               AtomicInt* cancelled, const Func1<int>& onProgress);
bool RecognizeScanText(const Pixmap*, const OcrEngine&, Str& text);
bool RecognizePageBitmap(const Pixmap*, const OcrEngine&, PageText& text, AtomicInt* cancelled);
RectF EngineMupdfScanArea(EngineBase*, int pageNo);
enum class PdfBookmarkEdit {
    Add,
    AddChild,
    Rename,
    Delete,
    SetPage,
    MoveUp,
    MoveDown,
    Indent,
    Outdent,
    MoveBefore,
    MoveAfter,
    MoveInto
};
bool EngineCanEditBookmark(EngineBase*, int bookmarkId, PdfBookmarkEdit);
// Indexed by the one-based outline IDs. Selecting a parent includes its subtree.
int EnginePdfBookmarkCount(EngineBase*, const Vec<u8>* selection = nullptr);
bool EngineDeletePdfBookmarks(EngineBase*, const Vec<u8>& selection);
// pos: where on pageNo the bookmark goes to (page coordinates); a negative x
// or y leaves that one unset (keep the reader's horizontal position / the
// page top)
bool EngineEditPdfBookmark(EngineBase*, int bookmarkId, PdfBookmarkEdit, Str title, int pageNo,
                           PointF pos = PointF(-1, -1), int targetId = 0);
int EnginePdfBookmarkRevision(EngineBase*);
void EngineRefreshPdfBookmarks(EngineBase*, const Func0& onChanged);

// digitally signing a PDF (SignDocumentDialog.cpp drives this)
// appearance flag bits match mupdf's PDF_SIGNATURE_SHOW_* (logo is never used)
constexpr int kPdfSignShowLabels = 1;
constexpr int kPdfSignShowDN = 2;
constexpr int kPdfSignShowDate = 4;
constexpr int kPdfSignShowTextName = 8;
constexpr int kPdfSignShowGraphicName = 16;
constexpr int kPdfSignDefaultAppearance =
    kPdfSignShowLabels | kPdfSignShowDN | kPdfSignShowDate | kPdfSignShowTextName | kPdfSignShowGraphicName;

struct PdfSignArgs {
    Str requiredSha256;       // MCP: fingerprint of the only certificate authorized to sign
    Str certPath;             // .pfx / .p12 holding the certificate + private key
    Str certPassword;         // password protecting it, may be empty
    Str certThumbprint;       // SHA-1 of a CurrentUser\MY cert; if set, used instead of certPath
    Str reason;               // optional, shown in the signature
    Str location;             // optional, shown in the signature
    Str fieldName;            // existing unsigned signature field to fill in
    int pageNo = 1;           // page for a new field, when fieldName is empty
    RectF rect;               // where the new field goes; empty uses mupdf's default box
    int appearanceFlags = -1; // -1 = kPdfSignDefaultAppearance
    Str imagePath;            // optional PNG/JPEG drawn on the left of the appearance
    // 0: approval signature; else a certifying signature with this DocMDP
    // permission (kPdfCertify*), which must be the document's first signature
    int certifyLevel = 0;
    // the field's /Lock /Action /All: form fields can't change after signing
    bool lockFields = false;
    // PDF 2.0 "lock document after signing": /Lock /P 1 and /P 1 in the
    // FieldMDP transform; the last signer's counterpart of certifying
    bool lockDocument = false;
};

// DocMDP /P: what a certified document still allows
constexpr int kPdfCertifyNoChanges = 1;
constexpr int kPdfCertifyFormsAndSigning = 2;
constexpr int kPdfCertifyFormsSigningAndAnnots = 3;

void EngineMupdfGetUnsignedSignatureFields(EngineBase*, StrVec& names, Vec<int>& pageNos);
int EngineMupdfCountSignedSignatures(EngineBase*);
bool EngineMupdfHasOfdSignatures(EngineBase*);
bool EngineMupdfIsOfd(EngineBase*);
bool EngineMupdfSaveAsPdf(EngineBase*, Str destPath);
bool EngineMupdfSaveAsDocx(EngineBase*, const Vec<int>& pages, Str destPath);
bool EngineMupdfExtractPagesToPdf(EngineBase*, const Vec<int>& pages, Str destPath);
bool IsUnsignedSignatureWidget(Annotation*, TempStr* fieldNameOut);
#if OS_WIN
TempStr SigningCertificateSha256Temp(Str path, Str password);
#endif
bool EngineMupdfSignDocument(EngineBase*, const PdfSignArgs&, Str* errOut);
// a signature field's check, for `cli verify`
struct PdfSigCheck {
    int pageNo = 0; // 0: not on a page
    bool isSigned = false;
    bool isTimestamp = false;
    Str signer; // owned
    // the signed bytes are as they were signed
    bool digestOk = false;
    // the signer's certificate chains to a trusted root
    bool certOk = false;
    Str certError; // owned, why not
    // the file was changed (an incremental update) after this signature
    bool changedAfter = false;
    ~PdfSigCheck();
};
// false if the signatures can't be checked (not a PDF, no verifier)
bool EngineMupdfVerifySignatures(EngineBase*, Vec<PdfSigCheck*>& out);
void ListWindowsSigningCertificates(StrVec& thumbprints, StrVec& labels);

enum class SigVerdict {
    ValidQualified,
    Valid,
    Unknown,
    Invalid,
};
// one signature, for showing without going back to the engine
struct PdfSigEntry {
    SigVerdict verdict = SigVerdict::Unknown;
    bool isDocTimestamp = false;
    int pageNo = 0;
    // in page coordinates; empty for a signature that isn't visible
    RectF rect;
    Str signer;
    Str status;
    // the lines of details that say why that's the status
    Str validity;
    Str details;
    Str certDer;
    ~PdfSigEntry();
};
struct PdfSigSummary {
    // not counting document timestamps
    int nSigned = 0;
    int nQualified = 0;
    bool anyInvalid = false;
    bool anyUnknown = false;
};
struct PdfSigResult {
    PdfSigSummary sum;
    Vec<PdfSigEntry*> entries;
    // closed for this tab
    bool barDismissed = false;
    int hoveredMark = -1;
    ~PdfSigResult();
};

#if OS_WIN
struct EutlLookup;
void SetEutlLookup(const EutlLookup* lookup);
void EngineMupdfFetchRevocation(EngineBase* engine);
PdfSigResult* EngineMupdfCheckSignatures(EngineBase* engine, const Vec<Str>* trustedCerts = nullptr);
struct PdfSigCert {
    PdfSigCert* next = nullptr;
    Str label;
    Str der;
    ~PdfSigCert();
};
PdfSigCert* EngineMupdfGetSignatureCerts(EngineBase*);
void FreePdfSigCerts(PdfSigCert*);
#endif
IPageElement* EngineMupdfElementAtPosWait(EngineBase* engine, int pageNo, PointF pt);
void EngineMupdfGetPageWidgets(EngineBase*, int pageNo, Vec<Annotation*>& out);
Annotation* EngineMupdfGetAdjacentWidget(EngineBase*, Annotation* cur, bool forward);
void EngineMupdfGetFormFieldHighlightRects(EngineBase*, int pageNo, Annotation* skip, Vec<RectF>& out);
void EngineMupdfSetDisableJavaScript(bool disable);

// What a PDF's JavaScript asked the app to do: app.alert(), doc.print(),
// app.launchURL(), doc.mailDoc() (as a mailto: url), app.execMenuItem().
enum class PdfScriptEventKind {
    Alert,
    Print,
    LaunchUrl,
    MailDoc,
    MenuItem,
};
struct PdfScriptEvent {
    PdfScriptEventKind kind = PdfScriptEventKind::Alert;
    // the document's engine, only to find its tab: an event can outlive it
    EngineBase* engine = nullptr;
    Str title;   // Alert
    Str message; // Alert; menu item name for MenuItem
    Str url;     // LaunchUrl, MailDoc
};
// Called on whichever thread ran the script (document loading, rendering, a
// form edit), with engine locks held: copy what you need and return. The
// event's strings are only valid during the call.
using PdfScriptEventHandler = void (*)(const PdfScriptEvent&);
// install before loading documents; PdfPreview/PdfFilter install none
void EngineMupdfSetScriptEventHandler(PdfScriptEventHandler);
TempStr PdfMailtoUrlTemp(Str to, Str cc, Str bcc, Str subject, Str body);

float EngineMupdfSetEbookLayoutAspect(float dyOverDx);
void EngineMupdfSetAllowExternalImages(bool allow);
void EngineMupdfSetAutoHeadingToc(bool enable);
enum class AnnotAuthorVisibility {
    Hide,
    Show
};
void EngineMupdfSetAnnotAuthorInTooltip(AnnotAuthorVisibility);
void EngineMupdfToggleCadEnhance(EngineBase* engine);
bool EngineMupdfCadEnhanceActive(EngineBase* engine);
void EngineMupdfInvalidateDarkMode(EngineBase* engine);

// a row in the Layers sidebar view: a layer (optional content group) to turn on
// or off, or a label grouping the layers under it
enum class PdfLayerKind : u8 {
    Label,
    Checkbox,
    Radio
};
struct PdfLayerRow {
    Str text; // owned
    int depth = 0;
    PdfLayerKind kind = PdfLayerKind::Checkbox;
    bool on = false;
    bool locked = false;
    ~PdfLayerRow() { str::Free(text); }
};
bool EngineMupdfHasLayers(EngineBase*);
void EngineMupdfGetLayerRows(EngineBase*, Vec<PdfLayerRow*>& out);
bool EngineMupdfToggleLayerRow(EngineBase*, int row);
TempStr EngineMupdfChangedLayerStatesTemp(EngineBase*);
bool EngineMupdfPagePathPoints(EngineBase*, int pageNo, Vec<PointF>& out);
Str EngineMupdfImageAsPng(EngineBase*, int pageNo, int imageIdx);
bool EngineMupdfReplaceImage(EngineBase*, int pageNo, int imageIdx, Str imageData);
void EngineMupdfSetLayerStates(EngineBase*, Str states);
Str EngineMupdfLoadAttachment(EngineBase*, int attachmentNo);
Str EngineMupdfLoadAnnotAttachment(EngineBase*, int objNum);
Str EngineMupdfLoadEmbedded(EngineBase*, PageDestination*);
struct EpubNarrationClip {
    Str target;
    Str audio;
    double begin = 0;
    double end = -1;
    int chapter = 0;
};
struct EpubNarrationRect {
    Location loc;
    RectF rect;
};
bool EngineMupdfIsEpub(EngineBase*);
RectF EngineMupdfEpubLinkPreview(EngineBase*, IPageDestination*);
void EngineMupdfLoadNarration(EngineBase*, Arena*, Vec<EpubNarrationClip>&);
int EngineMupdfFindNarration(EngineBase*, const Vec<EpubNarrationClip>&, Location, float y);
Location EngineMupdfNarrationPage(EngineBase*, Str target, RectF&, Vec<EpubNarrationRect>&);
Str EngineMupdfNarrationAudio(EngineBase*, Str path);
TempStr EngineMupdfGetPdfInfo(Str path, Str password);
TempStr EngineMupdfGetPdfOutline(Str path);
int EngineMupdfEbookToPdf(Str srcPath, Str dstPath, float pageDx, float pageDy, float fontSize);
struct Pixmap;
struct IPageElement;
#if !OS_WIN
Pixmap* EngineMupdfPageImagePixmap(EngineBase*, IPageElement*);
#endif
Pixmap* PageElementImagePixmap(EngineBase*, IPageElement*);

bool IsEnginePsAvailable();
bool IsEnginePsSupportedFileType(FileType);
EngineBase* CreateEnginePsFromFile(Str fileName);
TempStr GetGhostscriptPathTemp();

bool IsEngineDviAvailable();
bool IsEngineDviSupportedFileType(FileType);
EngineBase* CreateEngineDviFromFile(Str fileName);
void DeleteStaleDviCache();

/* EngineCaj.cpp */
enum class CajError {
    None,
    NoConverter,
    DownloadFailed,
    ConverterDidNotRun,
    ConversionFailed,
    TimedOut,
};

bool IsEngineCajAvailable();
bool IsEngineCajSupportedFileType(FileType);
CajError GetCajError(Str path, u32* codeOut);
bool ConvertCajToPdf(Str src, Str dst);
EngineBase* CreateEngineCajFromFile(Str fileName, PasswordUI* pwdUI);
void DeleteStaleCajCache();

bool IsSupportedFileType(FileType kind, bool enableEngineEbooks);

EngineBase* CreateEngineFromFile(Str filePath, PasswordUI* pwdUI, bool enableChmEngine,
                                 Func1<file::CopyProgress*> copyProgress = {});
EngineBase* CreateEngineFromData(Str data, Str nameHint, PasswordUI* pwdUI);

bool IsOpenCachePath(Str path);
TempStr MaybeCopyEphemeralHostFile(Str path);
void DeleteOpenCacheCopy(Str path);
bool IsTemporaryFile(Str path);
TempStr TemporaryFileDestDirTemp();
TempStr TemporaryFileCopyPathTemp(Str src, Str dir, bool* reuse);
TempStr CopyTemporaryFileTo(Str src, Str dir);
TempStr MaybeAutoCopyTemporaryFile(Str path);

bool EngineSupportsAnnotations(EngineBase*);
bool EngineGetAnnotations(EngineBase*, Vec<Annotation*>&);
bool EngineHasUnsavedAnnotations(EngineBase*);
bool EngineHasRedactMarks(EngineBase*);
bool EngineHasRedactMarksNoWait(EngineBase*);
bool EngineHasUserRedactMarks(EngineBase*);
Annotation* EngineGetAnnotationAtPos(EngineBase*, int pageNo, PointF pos, float padding, Annotation*);
Annotation* EngineGetWidgetAtPos(EngineBase*, int pageNo, PointF pos);
