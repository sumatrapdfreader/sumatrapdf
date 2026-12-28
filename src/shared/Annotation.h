/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

struct Pixmap;
struct fz_context;
struct pdf_annot;

RectF PdfAnnotBounds(fz_context*, pdf_annot*);

// for fast conversions, must match the order of pdf_annot_type enum in annot.h
enum class AnnotationType {
    Text = 0,
    Link = 1,
    FreeText = 2,
    Line = 3,
    Square = 4,
    Circle = 5,
    Polygon = 6,
    PolyLine = 7,
    Highlight = 8,
    Underline = 9,
    Squiggly = 10,
    StrikeOut = 11,
    Redact = 12,
    Stamp = 13,
    Caret = 14,
    Ink = 15,
    Popup = 16,
    FileAttachment = 17,
    Sound = 18,
    Movie = 19,
    RichMedia = 20,
    Widget = 21,
    Screen = 22,
    PrinterMark = 23,
    TrapNet = 24,
    Watermark = 25,
    ThreeD = 26,
    Projection = 27,
    Last = 27,
    Unknown = -1
};

enum class AnnotationChange {
    Add,
    Remove,
    Modify,
};

enum class InkEraseResult {
    None,
    Changed,
    Empty,
};

class EngineBase;
class EngineMupdf;
extern "C" struct pdf_annot;

SeqStrings AnnotationTextIcons();

AnnotationType AnnotationTypeFromName(Str);
Str AnnotationTypeName(AnnotationType);

// The annotation a cut is waiting to delete once its copy is pasted (see
// CutAnnotation). ~Annotation clears it, so it can never dangle. Both are
// inline: EngineMupdf.cpp deletes annotations in the mupdf-only targets
// (PdfFilter / PdfPreview), which don't link Annotation.cpp.
struct Annotation;
inline Annotation* gPendingCutAnnotation = nullptr;

// an user annotation on page
// It abstracts over pdf_annot so that we don't have to
// inlude mupdf to include Annotation
struct Annotation {
    // common to both smx and pdf
    AnnotationType type = AnnotationType::Unknown;
    int pageNo = -1;

    // in page coordinates
    RectF bounds;

    EngineMupdf* engine = nullptr;
    pdf_annot* pdfannot = nullptr; // not owned

    // AnnotMarkedText's cache: the page text under a text markup annotation
    // (owned) and the rect it was read for; a different rect means the quads
    // changed and the text is read again
    Str markedText;
    RectF markedTextRect;
    bool markedTextLoaded = false;

    ~Annotation() {
        if (this == gPendingCutAnnotation) {
            gPendingCutAnnotation = nullptr;
        }
        str::Free(markedText);
    }
};

struct AnnotCreateArgs {
    AnnotationType annotType = AnnotationType::Unknown;
    // the following are set depending on type of the annotation
    ParsedColor col;
    // bgCol for free text
    ParsedColor bgCol;
    // interior color (fill) for shapes like Square, Circle, Line
    ParsedColor interiorCol;
    // opacity for free text, 0-100, 0-fully transparent (invisible), 100-fully opaque
    // if 100 we don't actually set it (it's the default)
    int opacity = 100;
    bool copyToClipboard = false;
    // for free text, < 0 means not given
    int textSize = -1;
    // for free text, < 0 means not given
    int borderWidth = -1;
    // for free text, PDF /Q text alignment, < 0 means not given (MuPDF's left)
    int quadding = -1;
    // for free text, the rotation of the view the text should be upright in
    int viewRotation = 0;
    bool setContentToSelection = false;
    Str content;
    Pixmap* stampImage = nullptr;
    bool hasLineEnd = false;
    PointF lineEnd;
    const Vec<PointF>* polyLinePoints = nullptr;
    bool hasRect = false;
    RectF rect;
    bool inkHighlight = false;
    u64 inkGroupId = 0; // only freehand placement can join strokes
    const Vec<int>* inkStrokeCounts = nullptr;
    const Vec<PointF>* inkPoints = nullptr;
};

int PageNo(Annotation*);
EngineBase* AnnotationEngine(Annotation*);
RectF GetBounds(Annotation*);
RectF GetRect(Annotation*);
void SetRect(Annotation*, RectF);
int FreeTextViewRotation(Annotation*);
RectF RectPlacedInView(PointF topLeft, SizeF size, int viewRotation);
SizeF FreeTextBoxSize(Annotation*);
void GrowFreeTextBox(Annotation*, float height);
void SetQuadPointsAsRect(Annotation*, const Vec<RectF>&);
Vec<RectF> GetQuadPointsAsRect(Annotation*);

Str Author(Annotation*);
enum class ReviewStatus {
    None,
    Accepted,
    Rejected,
    Completed,
    Cancelled,
    Count
};
Str ReviewLabel(ReviewStatus);
ReviewStatus GetReviewStatus(Annotation*);
bool SetReviewStatus(Annotation*, ReviewStatus);
bool SetAuthor(Annotation*, Str);
time_t ModificationDate(Annotation*);
bool SetModificationDate(Annotation*, time_t);
void SetModificationDateToNow(Annotation*);
int PopupId(Annotation*); // -1 if not exist
Str AnnotationReadableNameTemp(AnnotationType tp);
AnnotationType Type(Annotation*);

// free text font style bits
constexpr int kFreeTextBold = 1;
constexpr int kFreeTextItalic = 2;
constexpr int kFreeTextUnderline = 4;
constexpr int kFreeTextStrikeout = 8;
// vertical alignment in the box; neither bit: top
constexpr int kFreeTextVMiddle = 16;
constexpr int kFreeTextVBottom = 32;
constexpr int kFreeTextVAlignMask = kFreeTextVMiddle | kFreeTextVBottom;
extern SeqStrings gBase14FontFamilies; // "Courier\0Helvetica\0Times\0"

bool IsBase14FontFamily(Str);
Str FreeTextFontFamily(Annotation*);
int FreeTextFontStyle(Annotation*);
PdfColor DefaultAppearanceTextColor(Annotation*);
int DefaultAppearanceTextSize(Annotation*);
Str Contents(Annotation*);
PdfColor GetColor(Annotation*);      // kColorUnset if no color
PdfColor InteriorColor(Annotation*); // kColorUnset if no color
// placeholder contents of a free text annotation created without explicit
// content; the placement preview shows it, so both must use this
// an array, not a const char*, so StrL() can take its compile-time length
constexpr char kDefaultFreeTextContent[] = "This is a text...";
// PDF /Q: how free text is aligned in its box ("Text Alignment" in the
// annotation editor). Right is also what right-to-left scripts want.
constexpr int kQuaddingLeft = 0;
constexpr int kQuaddingCenter = 1;
constexpr int kQuaddingRight = 2;
extern SeqStrings gQuaddingNames; // "Left\0Center\0Right\0"

int QuaddingFromName(Str);
int Quadding(Annotation*);
int BorderWidth(Annotation*);
int BorderCloudiness(Annotation*); // 0 plain, 1 small scallops, 2 large
Str IconName(Annotation*);         // empty if no icon
int Opacity(Annotation*);
void GetLineEndingStyles(Annotation*, int* start, int* end);
bool GetLinePoints(Annotation*, PointF& start, PointF& end);
void SetLinePoints(Annotation*, PointF start, PointF end);
Vec<PointF> GetVertices(Annotation*);
void SetVertices(Annotation*, const Vec<PointF>&);
bool ToggleInkHighlight(Annotation*);
void GetInkList(Annotation*, Vec<int>&, Vec<PointF>&);
bool EraseInkStrokes(Vec<int>&, Vec<PointF>&, PointF, float);
InkEraseResult EraseAnnotationInk(Annotation*, PointF, float);

void SetFreeTextFont(Annotation*, Str family, int style);
void SetDefaultAppearanceTextSize(Annotation*, int);
void SetDefaultAppearanceTextColor(Annotation*, PdfColor);
bool SetContents(Annotation*, Str);
bool SetColor(Annotation*, PdfColor);
bool SetInteriorColor(Annotation*, PdfColor);
bool SetQuadding(Annotation*, int);
void SetBorderWidth(Annotation*, int);
void SetBorderCloudiness(Annotation*, int);
void SetOpacity(Annotation*, int);
void SetIconName(Annotation*, Str);
bool HasEmbeddedFile(Annotation*);
Str EmbeddedFileNameTemp(Annotation*);
Str LoadEmbeddedFile(Annotation*);
bool SetEmbeddedFileFromPath(Annotation*, Str);
void SetLineEndStyles(Annotation*, int end);
void SetLineStartStyles(Annotation*, int start);

int GetWidgetType(Annotation*);
// which mouse cursor a form field warrants on hover. None for non-widgets and
// read-only fields, Text (I-beam) for text/combo/listbox, Button (hand) for
// checkbox/radio.
enum class WidgetCursorKind {
    None,
    Text,
    Button
};
WidgetCursorKind GetWidgetCursorKind(Annotation*);
int GetWidgetFieldFlags(Annotation*);
Str GetWidgetValue(Annotation*);
float GetWidgetFontSize(Annotation*);
int GetWidgetMaxLen(Annotation*);
bool SetWidgetTextValue(Annotation*, Str value);
void GetWidgetChoiceOptions(Annotation*, StrVec& out);
bool SetWidgetChoiceValue(Annotation*, Str value);
bool ToggleFormButton(Annotation*);

bool AnnotationIsLive(Annotation*);

void DeleteAnnotationWithoutUI(Annotation*);
bool AnnotationCanBeMoved(AnnotationType);
bool AnnotationIsTextMarkup(AnnotationType);
bool AnnotationCanBeResized(AnnotationType);
bool AnnotationCanBeCopied(AnnotationType);
bool AnnotationSupportsColor(AnnotationType);
bool AnnotationSupportsBorder(AnnotationType);
bool AnnotationSupportsInteriorColor(AnnotationType);
bool AnnotationSupportsOpacity(AnnotationType);

bool CopyAnnotation(Annotation*);
bool CutAnnotation(Annotation*);
Annotation* TakeCutAnnotation();
bool EngineOwnsAnnotation(EngineBase*, Annotation*);
bool HasCopiedAnnotation();
void FreeAnnotationClipboard();
Annotation* PasteCopiedAnnotation(EngineBase*, int pageNo, PointF topLeft);

AnnotationType CmdIdToAnnotationType(int cmdId);
