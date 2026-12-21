/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Ported from the SumatraPDF+ fork by tinypocket
// (github.com/tinypocket/sumatrapdf, branch sumatraplus-ui-updates).

// Editing what is drawn on a PDF page: the text lines, images and shapes in
// its content stream (as opposed to annotations, which sit on top of it).
// See PdfContentEdit.cpp for how elements are found and rewritten.

class EngineBase;
struct fz_context;
struct fz_font;

enum class PdfElemKind {
    Text,
    Image,
    Path,
    Shading,
    Form,
};

struct PdfElem {
    PdfElemKind kind = PdfElemKind::Path;
    // in page coordinates (the same space as annotation bounds)
    RectF bbox;
    // text elements: the line's text (utf8, owned) and its look
    Str text;
    float fontSize = 0; // in page units
    // 0x00BBGGRR (the layout of a Windows COLORREF); 0 when not known
    u32 color = 0;
    // a shape or picture covering most of the page (a background); not
    // picked by clicking, so a click on an empty spot still scrolls
    bool background = false;
    // which parts (see PdfContentEdit.cpp) make this element
    int firstPart = 0;
    int nParts = 0;
};

// an affine transform in page coordinates:
// x' = a*x + c*y + e, y' = b*x + d*y + f
struct PdfEditMatrix {
    float a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
};

struct PdfPageContent;

PdfPageContent* PdfContentLoad(EngineBase* engine, int pageNo);
void PdfContentFree(PdfPageContent*);
int PdfContentPageNo(PdfPageContent*);
int PdfContentCount(PdfPageContent*);
PdfElem* PdfContentElem(PdfPageContent*, int idx);
// the smallest element at pt (page coordinates), -1 if none
int PdfContentHitTest(PdfPageContent*, PointF pt, float slack);

// Each edit rewrites the page's content and is one undo step of the document
// (MuPDF's journal). Refused when the page's content is no longer what the
// elements were found in (e.g. after an undo). The PdfPageContent no longer
// matches the page after a successful edit: load it again.
bool PdfContentTransformElem(EngineBase*, PdfPageContent*, int idx, PdfEditMatrix m);
bool PdfContentDeleteElem(EngineBase*, PdfPageContent*, int idx);
// errOut (optional, static string) says why the text couldn't be set
bool PdfContentSetText(EngineBase*, PdfPageContent*, int idx, Str utf8, const char** errOut);

//--- the content stream's tokenizer, exposed for unit tests

enum class PdfOpKind : u8 {
    Other,
    q,
    Q,
    cm,
    BT,
    ET,
    Tm,
    Td,
    TD,
    TStar,
    TL,
    Tf,
    Tj,
    TJ,
    Quote,
    DQuote,
    PathCons,
    PathPaint,
    PathEnd, // n: ends a path without painting it (used for clipping)
    Clip,
    Do,
    BI,
    sh,
};

constexpr int kMaxOpNums = 6;
constexpr int kOpNameLen = 64;

struct PdfOp {
    // the op's bytes run from the previous op's end (so leading whitespace is
    // included) to here
    int end = 0;
    PdfOpKind kind = PdfOpKind::Other;
    int nNums = 0;
    float nums[kMaxOpNums]{}; // the last numeric operands
    char name[kOpNameLen]{};  // the last name operand: font for Tf, XObject for Do
};

PdfOpKind PdfContentOpKind(const char* keyword);
bool PdfContentTokenize(fz_context* ctx, Str data, Vec<PdfOp>& ops);
// a number as PDF wants it: a plain decimal, never an exponent (out >= 64 bytes)
void PdfContentFormatNum(float v, char* out);
// a font (not a standard one) that has every rune, or null. The caller drops it.
fz_font* PdfContentLoadFontForRunes(fz_context* ctx, bool serif, const int* runes, int nRunes);
