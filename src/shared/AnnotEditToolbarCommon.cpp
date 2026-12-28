/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "../ext/mupdf/source/pdf/annotation-icons.h"
#include "base/File.h"
#include "base/UITask.h"
#include "gui/Dpi.h"
#include "gui/UIModels.h"
#include "gui/PlatformFont.h"
#include "Settings.h"
#include "Annotation.h"
#include "PdfDate.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "Theme.h"
#include "Translations.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "Notifications.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Commands.h"
#include "Toolbar.h"
#include "AppSettings.h"
#include "FormFields.h"
#include "AnnotFilterToolbar.h"
#include "SvgIcons.h"
#include "CommandPalette.h"
#include "AnnotTextPopup.h"
#include "AnnotPlacement.h"
#include "AnnotPlacementCommon.h"
#include "AnnotEditToolbar.h"
#include "AnnotEditToolbarCommon.h"

bool BarIsDark() {
    return !IsLightColor(ThemeWindowBackgroundColor());
}

Color BarBg() {
    if (BarIsDark()) {
        return ThemeWindowBackgroundColor();
    }
    Color contentBg;
    ThemePageRenderColors(contentBg);
    return AccentColor(contentBg, 12);
}

Color BarBorderColor() {
    if (BarIsDark()) {
        return AccentColor(ThemeWindowControlBackgroundColor(), 35);
    }
    return AccentColor(BarBg(), 8);
}

Color BarTextColor() {
    if (BarIsDark()) {
        return ThemeWindowTextColor();
    }
    return MkRgb(27, 29, 33);
}

Color BarMutedTextColor() {
    if (BarIsDark()) {
        return ThemeWindowTextDisabledColor();
    }
    return MkRgb(92, 96, 104);
}

Str KindName(AnnotEditKind kind) {
    switch (kind) {
        case AnnotEditKind::Color:
            return StrL("color");
        case AnnotEditKind::InteriorColor:
            return StrL("interiorColor");
        case AnnotEditKind::Opacity:
            return StrL("opacity");
        case AnnotEditKind::Border:
            return StrL("border");
        case AnnotEditKind::FontName:
            return StrL("font");
        case AnnotEditKind::Bold:
            return StrL("bold");
        case AnnotEditKind::Italic:
            return StrL("italic");
        case AnnotEditKind::Underline:
            return StrL("underline");
        case AnnotEditKind::Strikeout:
            return StrL("strikeout");
        case AnnotEditKind::TextColor:
            return StrL("textColor");
        case AnnotEditKind::TextSize:
            return StrL("textSize");
        case AnnotEditKind::Alignment:
            return StrL("alignment");
        case AnnotEditKind::VAlign:
            return StrL("valign");
        case AnnotEditKind::Cloud:
            return StrL("cloud");
        case AnnotEditKind::Icon:
            return StrL("icon");
        case AnnotEditKind::Contents:
            return StrL("contents");
        case AnnotEditKind::LineStart:
            return StrL("lineStart");
        case AnnotEditKind::LineEnd:
            return StrL("lineEnd");
        case AnnotEditKind::AttachFile:
            return StrL("attachFile");
        case AnnotEditKind::SaveAttachment:
            return StrL("saveAttachment");
        case AnnotEditKind::Delete:
            return StrL("delete");
    }
    return StrL("?");
}

// annotation types whose GetColor() is a background, not the ink color
bool AnnotationColorIsBackground(AnnotationType tp) {
    return tp == AnnotationType::FreeText || tp == AnnotationType::Text;
}

// shapes whose color is their border's: the color chip's drop-down also sets
// the border's width, so they have no Border Width chip
bool AnnotationBorderInColorChip(AnnotationType tp) {
    return tp == AnnotationType::Square || tp == AnnotationType::Circle || tp == AnnotationType::Polygon;
}

static Str DefaultAnnotIconName(AnnotationType type) {
    switch (type) {
        case AnnotationType::Text:
            return StrL("Note");
        case AnnotationType::FileAttachment:
            return StrL("PushPin");
        case AnnotationType::Sound:
            return StrL("Speaker");
        case AnnotationType::Stamp:
            return StrL("Draft");
        default:
            return {};
    }
}

// a name from the type's list, so the chip can paint it after the temp arena resets
Str ResolvedAnnotIconName(Annotation* annot) {
    SeqStrings icons = AnnotationIconNames(annot);
    if (!icons) {
        return {};
    }
    int idx = SeqStrIndexIS(icons, IconName(annot));
    if (idx < 0) {
        idx = SeqStrIndexIS(icons, DefaultAnnotIconName(Type(annot)));
    }
    if (idx < 0) {
        idx = 0;
    }
    return SeqStrByIndex(icons, idx);
}

// clang-format off
// in gBase14FontFamilies order
SeqStrings gBase14ReadableNames = "Courier\0Helvetica\0TimesRoman\0";
// clang-format on

int StyleBitForKind(AnnotEditKind kind) {
    switch (kind) {
        case AnnotEditKind::Bold:
            return kFreeTextBold;
        case AnnotEditKind::Italic:
            return kFreeTextItalic;
        case AnnotEditKind::Underline:
            return kFreeTextUnderline;
        case AnnotEditKind::Strikeout:
            return kFreeTextStrikeout;
        default:
            return 0;
    }
}

// a text box's vertical alignment: 0 top, 1 middle, 2 bottom
int VAlignOfStyle(int style) {
    if (style & kFreeTextVMiddle) {
        return 1;
    }
    return (style & kFreeTextVBottom) ? 2 : 0;
}

// the Vertical Alignment chip goes top, middle, bottom, top
int NextVAlignStyle(int style) {
    static const int bits[] = {kFreeTextVMiddle, kFreeTextVBottom, 0};
    return (style & ~kFreeTextVAlignMask) | bits[VAlignOfStyle(style)];
}

// chips paint after the temp arena resets, so a family they show must outlive it
static Str InternFontFamily(Str family) {
    static Vec<Str> families;
    for (Str f : families) {
        if (str::Eq(f, family)) {
            return f;
        }
    }
    Str dup = str::Dup(family);
    VecAppend(families, dup);
    return dup;
}

Str FontFamilyLabel(Str family) {
    int idx = SeqStrIndexIS(gBase14FontFamilies, family);
    if (idx >= 0) {
        return SeqStrByIndex(gBase14ReadableNames, idx);
    }
    return InternFontFamily(family);
}

static TempStr FontDescriptionTemp(Str family, int style) {
    str::Builder s;
    s.Append(FontFamilyLabel(family));
    if (style & kFreeTextBold) {
        s.Append(fmt(" %s", Tr("Bold")));
    }
    if (style & kFreeTextItalic) {
        s.Append(fmt(" %s", Tr("Italic")));
    }
    if (style & kFreeTextUnderline) {
        s.Append(fmt(" %s", Tr("Underline")));
    }
    if (style & kFreeTextStrikeout) {
        s.Append(fmt(" %s", Tr("Strikethrough")));
    }
    return ToStrTemp(s);
}

void AppendStyleToggle(Vec<AnnotEditItem>& out, AnnotEditKind kind, int style, Str tooltip) {
    AnnotEditItem it;
    it.kind = kind;
    it.number = (style & StyleBitForKind(kind)) ? 1 : 0;
    it.tooltip = tooltip;
    VecAppend(out, it);
}

const char* MupdfIconStream(Str name) {
    if (str::EqI(name, StrL("Comment"))) {
        return icon_comment;
    }
    if (str::EqI(name, StrL("Key"))) {
        return icon_key;
    }
    if (str::EqI(name, StrL("Note"))) {
        return icon_note;
    }
    if (str::EqI(name, StrL("Help"))) {
        return icon_help;
    }
    if (str::EqI(name, StrL("NewParagraph"))) {
        return icon_new_paragraph;
    }
    if (str::EqI(name, StrL("Paragraph"))) {
        return icon_paragraph;
    }
    if (str::EqI(name, StrL("Insert"))) {
        return icon_insert;
    }
    if (str::EqI(name, StrL("Graph"))) {
        return icon_graph;
    }
    if (str::EqI(name, StrL("PushPin"))) {
        return icon_push_pin;
    }
    if (str::EqI(name, StrL("Paperclip"))) {
        return icon_paperclip;
    }
    if (str::EqI(name, StrL("Tag"))) {
        return icon_tag;
    }
    if (str::EqI(name, StrL("Speaker"))) {
        return icon_speaker;
    }
    if (str::EqI(name, StrL("Mic"))) {
        return icon_mic;
    }
    return icon_star;
}

static bool IsPdfPathOpChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '*';
}

static void SkipPdfPathWs(const char*& p) {
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') {
        p++;
    }
}

static float PdfPathPop(float* stk, int& top) {
    if (top <= 0) {
        return 0;
    }
    return stk[--top];
}

// Feeds a pdf_write_icon_appearance glyph stream (m/l/c/re/h/cm/f) to sink, points transformed by its cm.
void ParseMupdfIconPath(MupdfIconPathSink& sink, const char* s) {
    float stk[32];
    int top = 0;
    // the current transform (a b c d e f), as a PDF `cm` leaves it
    float m[6] = {1, 0, 0, 1, 0, 0};
    auto xf = [&m](float x, float y) -> PointF { return {x * m[0] + y * m[2] + m[4], x * m[1] + y * m[3] + m[5]}; };

    const char* p = s;
    for (;;) {
        SkipPdfPathWs(p);
        if (*p == 0) {
            break;
        }
        if (*p == '.' || *p == '-' || *p == '+' || (*p >= '0' && *p <= '9')) {
            char* end = nullptr;
            float v = strtof(p, &end);
            if (end == p || top >= dimofi(stk)) {
                break;
            }
            stk[top++] = v;
            p = end;
            continue;
        }
        if (!IsPdfPathOpChar(*p)) {
            p++;
            continue;
        }
        const char* op = p;
        while (IsPdfPathOpChar(*p)) {
            p++;
        }
        int nOp = (int)(p - op);
        if (nOp == 1 && (op[0] == 'm' || op[0] == 'l') && top >= 2) {
            float y = PdfPathPop(stk, top);
            float x = PdfPathPop(stk, top);
            if (op[0] == 'm') {
                sink.MoveTo(xf(x, y));
            } else {
                sink.LineTo(xf(x, y));
            }
        } else if (nOp == 1 && op[0] == 'c' && top >= 6) {
            float y3 = PdfPathPop(stk, top);
            float x3 = PdfPathPop(stk, top);
            float y2 = PdfPathPop(stk, top);
            float x2 = PdfPathPop(stk, top);
            float y1 = PdfPathPop(stk, top);
            float x1 = PdfPathPop(stk, top);
            sink.CurveTo(xf(x1, y1), xf(x2, y2), xf(x3, y3));
        } else if (nOp == 2 && op[0] == 'r' && op[1] == 'e' && top >= 4) {
            float h = PdfPathPop(stk, top);
            float w = PdfPathPop(stk, top);
            float y = PdfPathPop(stk, top);
            float x = PdfPathPop(stk, top);
            sink.AddRect(xf(x, y), xf(x + w, y), xf(x + w, y + h), xf(x, y + h));
        } else if (nOp == 1 && op[0] == 'h') {
            sink.Close();
        } else if (nOp == 2 && op[0] == 'c' && op[1] == 'm' && top >= 6) {
            float f = PdfPathPop(stk, top);
            float e = PdfPathPop(stk, top);
            float d = PdfPathPop(stk, top);
            float c = PdfPathPop(stk, top);
            float b = PdfPathPop(stk, top);
            float a = PdfPathPop(stk, top);
            // the new matrix applies first, then the one in force
            float r[6] = {a * m[0] + b * m[2], a * m[1] + b * m[3],        c * m[0] + d * m[2],
                          c * m[1] + d * m[3], e * m[0] + f * m[2] + m[4], e * m[1] + f * m[3] + m[5]};
            memcpy(m, r, sizeof(r));
        } else {
            // 'f' and unknown ops: drop the operands, keep the path
            top = 0;
        }
    }
}

Color BarActiveBg() {
    if (BarIsDark()) {
        return AccentColor(ThemeWindowControlBackgroundColor(), 35);
    }
    return AccentColor(BarBg(), 22);
}

void AnnotChanged(WindowTab* tab) {
    if (!tab || !tab->win) {
        return;
    }
    NotifyAnnotationsChanged(tab);
    // a comment may have been added or removed under the pointer
    CommentHoverForget(tab->win);
    ToolbarUpdateStateForWindow(tab->win, false);
    MainWindowRerender(tab->win);
    UpdateAnnotEditToolbar(tab->win);
    UpdateAnnotFilterToolbar(tab->win);
}

// Edit the free text annotation under `pt`, if there is one and we are in
// Edit PDF mode.
bool StartFreeTextInPlaceEditAt(MainWindow* win, Point pt) {
    if (!win || !win->pdfAnnotationsToolbarEnabled) {
        return false;
    }
    WindowTab* tab = win->CurrentTab();
    DisplayModel* dm = win->AsFixed();
    if (!tab || !dm) {
        return false;
    }
    Annotation* annot = dm->GetAnnotationAtPos(pt, nullptr);
    if (!annot || Type(annot) != AnnotationType::FreeText) {
        return false;
    }
    SetSelectedAnnotation(tab, annot);
    return StartFreeTextInPlaceEdit(win, annot);
}

// clang-format off
static SeqStrings gFileAttachmentUcons = "Graph\0Paperclip\0PushPin\0Tag\0";

static SeqStrings gSoundIcons = "Speaker\0Mic\0";

static SeqStrings gStampIcons =
    "Approved\0AsIs\0Confidential\0Departmental\0Draft\0Experimental\0Expired\0Final\0ForComment\0ForPublicRelease\0NotApproved\0NotForPublicRelease\0Sold\0TopSecret\0";

// those are in order of pdf_line_ending enum in annot.h
SeqStrings gLineEndingStyles =
    "None\0Square\0Circle\0Diamond\0OpenArrow\0ClosedArrow\0Butt\0ROpenArrow\0RClosedArrow\0Slash\0";

static SeqStrings gColors =
    "Transparent\0Aqua\0Black\0Blue\0Fuchsia\0Gray\0Green\0Lime\0Maroon\0Navy\0Olive\0Orange\0Purple\0Red\0Silver\0Teal\0White\0Yellow\0";

static PdfColor gColorsValues[] = {
	0x00000000, /* transparent */
	0xff00ffff, /* aqua */
	0xff000000, /* black */
	0xff0000ff, /* blue */
	0xffff00ff, /* fuchsia */
	0xff808080, /* gray */
	0xff008000, /* green */
	0xff00ff00, /* lime */
	0xff800000, /* maroon */
	0xff000080, /* navy */
	0xff808000, /* olive */
	0xffffa500, /* orange */
	0xff800080, /* purple */
	0xffff0000, /* red */
	0xffc0c0c0, /* silver */
	0xff008080, /* teal */
	0xffffffff, /* white */
	0xffffff00, /* yellow */
};
// clang-format on

static TempStr GetKnownColorNameTemp(PdfColor c) {
    int n = dimofi(gColorsValues);
    for (int i = 0; i < n; i++) {
        if (c == gColorsValues[i]) {
            return SeqStrByIndex(gColors, i);
        }
    }
    return {};
}

void NotifyAnnotationsChanged(WindowTab* tab) {
    // what the pages draw changed: so did their margins
    DisplayModel* dm = tab ? tab->AsFixed() : nullptr;
    if (dm) {
        dm->RestartTrimScanIfNeeded(false);
    }
    if (tab && tab->win) {
        UpdateAnnotFilterToolbar(tab->win);
    }
    CommandPaletteOnAnnotationsChanged();
}

SeqStrings AnnotEditorLineEndingStyles() {
    return gLineEndingStyles;
}

SeqStrings AnnotationIconNames(Annotation* annot) {
    SeqStrings items = nullptr;
    if (annot) {
        switch (Type(annot)) {
            case AnnotationType::Text:
                items = AnnotationTextIcons();
                break;
            case AnnotationType::FileAttachment:
                items = gFileAttachmentUcons;
                break;
            case AnnotationType::Sound:
                items = gSoundIcons;
                break;
            case AnnotationType::Stamp:
                items = gStampIcons;
                break;
            default:
                break;
        }
    }
    return items;
}

static TempStr AnnotationColorNameTemp(PdfColor color) {
    TempStr known = GetKnownColorNameTemp(color);
    if (known) {
        return known;
    }
    str::Builder value;
    SerializePdfColor(color, value);
    return ToStrTemp(value);
}

static TempStr ShortAnnotationHoverValueTemp(Str value, int maxRunes = 72) {
    if (len(value) == 0) {
        return StrL("");
    }
    TempStr oneLine = str::NormalizeWSTemp(value);
    return ShortenStringUtf8Temp(oneLine, maxRunes);
}

static TempStr ShortAnnotationContentsTemp(Str value) {
    constexpr int kMaxRunes = 32;
    TempStr oneLine = str::NormalizeWSTemp(value);
    int nRunes = utf8StrLen((const u8*)CStrTemp(oneLine));
    if (nRunes >= 0 && nRunes <= kMaxRunes) {
        return oneLine;
    }

    int bytesToKeep = std::min(kMaxRunes, len(oneLine));
    if (nRunes >= 0) {
        bytesToKeep = 0;
        for (int i = 0; i < kMaxRunes; i++) {
            int runeBytes = utf8RuneLen((const u8*)oneLine.s + bytesToKeep);
            ReportIf(runeBytes <= 0);
            if (runeBytes <= 0) {
                break;
            }
            bytesToKeep += runeBytes;
        }
    } else if (len(oneLine) <= kMaxRunes) {
        return oneLine;
    }
    return str::JoinTemp(Str(oneLine.s, bytesToKeep), StrL("..."));
}

// Keep the hover card's rows in lockstep with the compact property toolbar.
// Metadata is always present; type-specific properties use the same visibility
// predicates as that toolbar.
void CollectAnnotationHoverRows(Annotation* annot, AnnotationHoverRows& rows) {
    Str contents = Contents(annot);
    if (len(contents) > 0) {
        rows.Add(StrL("contents"), Tr("Contents:"), ShortAnnotationContentsTemp(contents));
    }

    AnnotationType type = Type(annot);
    if (type == AnnotationType::FreeText) {
        int quadding = Quadding(annot);
        rows.Add(StrL("textAlignment"), Tr("Text Alignment:"), SeqStrByIndex(gQuaddingNames, quadding));

        rows.Add(StrL("textFont"), Tr("Text Font:"),
                 FontDescriptionTemp(FreeTextFontFamily(annot), FreeTextFontStyle(annot)));
        rows.Add(StrL("textSize"), Tr("Text Size:"), fmt("%d", DefaultAppearanceTextSize(annot)));
        rows.Add(StrL("textColor"), Tr("Text Color:"), AnnotationColorNameTemp(DefaultAppearanceTextColor(annot)));
    }

    if (type == AnnotationType::Line) {
        int start = 0;
        int end = 0;
        GetLineEndingStyles(annot, &start, &end);
        rows.Add(StrL("lineStart"), Tr("Line Start:"), SeqStrByIndex(gLineEndingStyles, start));
        rows.Add(StrL("lineEnd"), Tr("Line End:"), SeqStrByIndex(gLineEndingStyles, end));
    }

    Str icon = IconName(annot);
    if (AnnotationIconNames(annot) && icon) {
        rows.Add(StrL("icon"), Tr("Icon:"), ShortAnnotationHoverValueTemp(icon));
    }
    if (type == AnnotationType::FileAttachment) {
        Str attached = EmbeddedFileNameTemp(annot);
        if (attached) {
            rows.Add(StrL("attachedFile"), Tr("Attached File:"), ShortAnnotationHoverValueTemp(attached));
        }
    }
    if (AnnotationSupportsBorder(type)) {
        rows.Add(StrL("border"), Tr("Border:"), fmt("%d", BorderWidth(annot)));
    }
    if (AnnotationSupportsColor(type)) {
        Str label = AnnotationColorIsBackground(type) ? Tr("Background Color:") : Tr("Color:");
        rows.Add(StrL("color"), label, AnnotationColorNameTemp(GetColor(annot)));
    }
    if (AnnotationSupportsInteriorColor(type)) {
        rows.Add(StrL("interiorColor"), Tr("Interior Color:"), AnnotationColorNameTemp(InteriorColor(annot)));
    }
    if (AnnotationSupportsOpacity(type)) {
        rows.Add(StrL("opacity"), Tr("Opacity:"), fmt("%d", Opacity(annot)));
    }

    rows.Add(StrL("author"), Tr("Author:"), ShortAnnotationHoverValueTemp(Author(annot)));
    rows.Add(StrL("date"), Tr("Date:"), FormatPdfDateLocalTimeTemp(ModificationDate(annot)));
    int popupId = PopupId(annot);
    if (popupId >= 0) {
        rows.Add(StrL("popup"), Tr("Popup:"), fmt("%d 0 R", popupId));
    }
    RectF rect = GetBounds(annot);
    rows.Add(StrL("rect"), Tr("Rect:"), fmt("%d-%d@%d-%d", (int)rect.dx, (int)rect.dy, (int)rect.x, (int)rect.y));
}

Color AnnotationHoverBg() {
    return ThemeNotificationsBackgroundColor();
}

Color AnnotationHoverText() {
    return ThemeNotificationsTextColor();
}

bool SameRectF(RectF a, RectF b) {
    return a.x == b.x && a.y == b.y && a.dx == b.dx && a.dy == b.dy;
}

void OnAnnotsProgress(WindowTab* tab) {
    // posted from the load thread: the tab may have closed since
    if (!IsWindowTabValid(tab) || !IsMainWindowValidAndNotClosing(tab->win)) {
        return;
    }
    RefreshAnnotFilterAnnotations(tab->win);
    CommandPaletteOnAnnotationsChanged();
    MaybeAutoOpenAnnotList(tab);
}

// Dump selected-annotation and loaded-annot count for tests (issue-5933, issue-6023).
// no color at all would serialize like black
TempStr ColorDumpTemp(PdfColor c) {
    if (c == 0) {
        return fmt("none");
    }
    str::Builder out;
    SerializePdfColor(c, out);
    return ToStrTemp(out);
}

Color PdfToWinColor(PdfColor c) {
    u8 r;
    u8 g;
    u8 b;
    u8 a;
    UnpackPdfColor(c, r, g, b, a);
    return MkRgb(r, g, b);
}

u8 PdfColorAlpha(PdfColor c) {
    u8 r;
    u8 g;
    u8 b;
    u8 a;
    UnpackPdfColor(c, r, g, b, a);
    return a;
}

Color PdfToWinColorWithAlpha(PdfColor c) {
    u8 r;
    u8 g;
    u8 b;
    u8 a;
    UnpackPdfColor(c, r, g, b, a);
    return MkRgba(r, g, b, a);
}

PdfColor WinToPdfColor(Color c) {
    u8 r;
    u8 g;
    u8 b;
    u8 a;
    UnpackColor(c, r, g, b, a);
    // in a Color alpha 0 means opaque, in a PdfColor it means transparent
    return MkPdfColor(r, g, b, a == 0 ? 0xff : a);
}

// the same color, made fully opaque
PdfColor OpaquePdfColor(PdfColor c) {
    if (c == 0) {
        return 0;
    }
    u8 r;
    u8 g;
    u8 b;
    u8 a;
    UnpackPdfColor(c, r, g, b, a);
    return MkPdfColor(r, g, b, 0xff);
}

// a chip shows a color the way the page does: with the annotation's opacity
static PdfColor ColorWithOpacity(PdfColor c, Annotation* annot, bool withOpacity) {
    if (c == 0 || !withOpacity) {
        // no color at all; there is no opacity to show
        return c;
    }
    u8 r;
    u8 g;
    u8 b;
    u8 a;
    UnpackPdfColor(c, r, g, b, a);
    return MkPdfColor(r, g, b, (u8)Opacity(annot));
}

// the text a toolbar chip shows for item
TempStr ChipLabelTemp(const AnnotEditItem& item) {
    switch (item.kind) {
        case AnnotEditKind::Opacity:
            return fmt("%d%%", ((item.number * 100) + 127) / 255);
        case AnnotEditKind::Border:
        case AnnotEditKind::TextSize:
            return fmt("%d", item.number);
        case AnnotEditKind::Bold:
            return str::DupTemp(StrL("B"));
        case AnnotEditKind::Italic:
            return str::DupTemp(StrL("I"));
        case AnnotEditKind::Underline:
            return str::DupTemp(StrL("U"));
        case AnnotEditKind::Strikeout:
            return str::DupTemp(StrL("S"));
        case AnnotEditKind::Icon:
            return str::DupTemp(item.iconName);
        default:
            return str::DupTemp(item.text);
    }
}

void CollectItems(Annotation* annot, Vec<AnnotEditItem>& out) {
    VecReset(out);
    if (!AnnotationIsLive(annot)) {
        return;
    }
    AnnotationType type = Type(annot);
    bool isFreeText = type == AnnotationType::FreeText;

    if (type == AnnotationType::FileAttachment) {
        Str fileName;
        bool hasFile = HasEmbeddedFile(annot);
        if (hasFile) {
            fileName = EmbeddedFileNameTemp(annot);
            if (fileName) {
                fileName = path::GetBaseNameTemp(fileName);
            }
            if (len(fileName) == 0) {
                fileName = StrL("file");
            }
        }
        {
            AnnotEditItem it;
            it.kind = AnnotEditKind::AttachFile;
            it.tooltip = hasFile ? fmt(Tr("Replace %s with...").s, fileName) : Tr("Attach File");
            VecAppend(out, it);
        }
        if (hasFile) {
            AnnotEditItem it;
            it.kind = AnnotEditKind::SaveAttachment;
            it.tooltip = fmt(Tr("Save %s to disk").s, fileName);
            VecAppend(out, it);
        }
    }

    // free text is about its text, so the text's color leads
    if (isFreeText) {
        AnnotEditItem it;
        it.kind = AnnotEditKind::TextColor;
        it.color = ColorWithOpacity(DefaultAppearanceTextColor(annot), annot, AnnotationSupportsOpacity(type));
        it.tooltip = Tr("Text Color");
        VecAppend(out, it);
    }
    // a color chip is also the opacity chip: it shows the color as it looks on
    // the page and picking one sets the annotation's opacity too, so there is
    // no separate Opacity chip when there is a color to carry it
    bool colorCarriesOpacity = AnnotationSupportsOpacity(type) && AnnotationSupportsColor(type);
    if (AnnotationSupportsColor(type)) {
        AnnotEditItem it;
        it.kind = AnnotEditKind::Color;
        it.color = ColorWithOpacity(GetColor(annot), annot, colorCarriesOpacity);
        it.tooltip = AnnotationColorIsBackground(type) ? Tr("Background Color") : Tr("Color");
        if (AnnotationBorderInColorChip(type)) {
            it.tooltip = Tr("Border Color and Width");
        }
        VecAppend(out, it);
    }
    if (AnnotationSupportsInteriorColor(type)) {
        AnnotEditItem it;
        it.kind = AnnotEditKind::InteriorColor;
        it.color = ColorWithOpacity(InteriorColor(annot), annot, colorCarriesOpacity);
        it.tooltip = Tr("Interior Color");
        VecAppend(out, it);
    }
    // a revision cloud: clicking goes plain, small scallops, large scallops
    if (AnnotationBorderInColorChip(type)) {
        AnnotEditItem it;
        it.kind = AnnotEditKind::Cloud;
        it.number = BorderCloudiness(annot);
        it.tooltip = Tr("Cloudy Border");
        VecAppend(out, it);
    }
    if (AnnotationSupportsOpacity(type) && !colorCarriesOpacity) {
        AnnotEditItem it;
        it.kind = AnnotEditKind::Opacity;
        it.number = Opacity(annot);
        it.tooltip = Tr("Opacity");
        VecAppend(out, it);
    }
    // ink has no Border Width chip of its own: the stroke's width is the
    // Thickness slider of its color chip's drop-down. Same for the shapes.
    if (AnnotationSupportsBorder(type) && type != AnnotationType::Ink && !AnnotationBorderInColorChip(type)) {
        AnnotEditItem it;
        it.kind = AnnotEditKind::Border;
        it.number = BorderWidth(annot);
        it.tooltip = Tr("Border Width");
        VecAppend(out, it);
    }
    if (isFreeText) {
        {
            AnnotEditItem it;
            it.kind = AnnotEditKind::FontName;
            it.text = FontFamilyLabel(FreeTextFontFamily(annot));
            it.tooltip = Tr("Font");
            VecAppend(out, it);
        }
        int style = FreeTextFontStyle(annot);
        AppendStyleToggle(out, AnnotEditKind::Bold, style, Tr("Bold"));
        AppendStyleToggle(out, AnnotEditKind::Italic, style, Tr("Italic"));
        AppendStyleToggle(out, AnnotEditKind::Underline, style, Tr("Underline"));
        AppendStyleToggle(out, AnnotEditKind::Strikeout, style, Tr("Strikethrough"));
        {
            AnnotEditItem it;
            it.kind = AnnotEditKind::TextSize;
            it.number = DefaultAppearanceTextSize(annot);
            it.tooltip = Tr("Text Size");
            VecAppend(out, it);
        }
        {
            AnnotEditItem it;
            it.kind = AnnotEditKind::Alignment;
            it.number = Quadding(annot);
            it.tooltip = Tr("Text Alignment");
            VecAppend(out, it);
        }
        {
            AnnotEditItem it;
            it.kind = AnnotEditKind::VAlign;
            it.number = VAlignOfStyle(style);
            it.tooltip = Tr("Vertical Alignment");
            VecAppend(out, it);
        }
    }
    SeqStrings icons = AnnotationIconNames(annot);
    if (icons) {
        AnnotEditItem it;
        it.kind = AnnotEditKind::Icon;
        it.iconName = ResolvedAnnotIconName(annot);
        it.mupdfIcon = type != AnnotationType::Stamp;
        it.tooltip = Tr("Icon");
        VecAppend(out, it);
    }
    if (type == AnnotationType::Line) {
        int start = 0;
        int end = 0;
        GetLineEndingStyles(annot, &start, &end);
        {
            AnnotEditItem it;
            it.kind = AnnotEditKind::LineStart;
            it.lineEnding = start;
            it.lineIsStart = true;
            it.tooltip = Tr("Line Start");
            VecAppend(out, it);
        }
        {
            AnnotEditItem it;
            it.kind = AnnotEditKind::LineEnd;
            it.lineEnding = end;
            it.lineIsStart = false;
            it.tooltip = Tr("Line End");
            VecAppend(out, it);
        }
    }
    if (type != AnnotationType::Widget) {
        AnnotEditItem it;
        it.kind = AnnotEditKind::Contents;
        it.tooltip = isFreeText ? Tr("Edit text") : Tr("Edit Note");
        VecAppend(out, it);
    }
    if (type != AnnotationType::Widget) {
        // last, so a mis-aimed click lands on a harmless chip, not on delete
        AnnotEditItem it;
        it.kind = AnnotEditKind::Delete;
        it.tooltip = Tr("Delete");
        VecAppend(out, it);
    }
}

void ScheduleShowSelectedAnnotationView(WindowTab* tab) {
    if (!tab || tab->pendingShowSelectedAnnotation) {
        return;
    }
    tab->pendingShowSelectedAnnotation = true;
    PostForTab(tab, ShowSelectedAnnotationView, "ShowSelectedAnnot");
}

static void AddAnnotPage(Vec<int>& pages, int pageNo, int pageCount) {
    if (pageNo < 1 || pageNo > pageCount) {
        return;
    }
    if (VecContains(pages, pageNo)) {
        return;
    }
    VecAppend(pages, pageNo);
}

// Pages the background loader should finish first: current page (toolbar page
// even when visibleRatio is still 0), every page overlapping the viewport, and
// a context-menu annotation's page.
void CollectPriorityAnnotPages(WindowTab* tab, Annotation* extra, Vec<int>& pages) {
    VecReset(pages);
    if (!tab) {
        return;
    }
    DisplayModel* dm = tab->AsFixed();
    if (!dm) {
        return;
    }
    int n = dm->PageCount();
    int curr = dm->CurrentPageNo();
    if (curr < 1 || curr > n) {
        curr = 1;
    }
    AddAnnotPage(pages, curr, n);
    // The annotation window can follow a tab before its first layout (#6644).
    // PageVisible safely returns false until the page info is ready.
    for (int i = 1; i <= n; i++) {
        if (dm->PageVisible(i)) {
            AddAnnotPage(pages, i, n);
        }
    }
    if (extra) {
        AddAnnotPage(pages, extra->pageNo, n);
    }
}

// Load the priority pages' annotations now, the rest in the background.
void StartLoadingAnnotationsForUi(WindowTab* tab) {
    DisplayModel* dm = tab ? tab->AsFixed() : nullptr;
    if (!dm) {
        return;
    }
    EngineBase* engine = dm->GetEngine();
    if (!EngineSupportsAnnotations(engine)) {
        return;
    }
    Vec<int> firstPages;
    CollectPriorityAnnotPages(tab, tab->selectedAnnotation, firstPages);
    for (int pageNo : firstPages) {
        EngineMupdfLoadAnnotsForPage(engine, pageNo);
    }
    EngineMupdfStartLoadAllAnnotations(engine, firstPages, MkFunc0(OnAnnotsProgress, tab));
}

// how wide the stroke of an ink annotation is, from the Thickness slider of
// its color drop-down
void ChipThicknessPicked(AnnotEditToolbarBase* tb, int width) {
    WindowTab* tab = tb->tab;
    Annotation* annot = tab ? tab->selectedAnnotation : nullptr;
    if (!AnnotationIsLive(annot) || annot != tb->annot) {
        return;
    }
    if (BorderWidth(annot) == width) {
        return;
    }
    SetBorderWidth(annot, width);
    AnnotChanged(tab);
}

void ChipOpacityPicked(AnnotEditToolbarBase* tb, int percent) {
    WindowTab* tab = tb->tab;
    Annotation* annot = tab ? tab->selectedAnnotation : nullptr;
    if (!AnnotationIsLive(annot) || annot != tb->annot) {
        return;
    }
    int opacity = ((percent * 255) + 50) / 100;
    if (Opacity(annot) == opacity) {
        return;
    }
    SetOpacity(annot, opacity);
    AnnotChanged(tab);
}

static Str FreeTextMeasureFamily(Str family) {
#if OS_WIN
    if (str::EqI(family, StrL("Courier"))) {
        return StrL("Courier New");
    }
    if (str::EqI(family, StrL("Times")) || str::EqI(family, StrL("TimesRoman"))) {
        return StrL("Times New Roman");
    }
    if (len(family) == 0 || str::EqI(family, StrL("Helvetica"))) {
        return StrL("Arial");
    }
#else
    if (len(family) == 0) {
        return StrL("Helvetica");
    }
#endif
    return family;
}

float MeasureFreeTextHeight(Annotation* annot, Str text, int textSize, float scale, int width) {
    textSize = textSize > 0 ? textSize : 12;
    int fontPx = std::max(6, (int)lroundf((float)textSize * scale));
    int styleBits = FreeTextFontStyle(annot);
    PlatformFontStyle style = PlatformFontStyle::Regular;
    if (styleBits & kFreeTextBold) {
        style = style | PlatformFontStyle::Bold;
    }
    if (styleBits & kFreeTextItalic) {
        style = style | PlatformFontStyle::Italic;
    }
    float sizePt = (float)fontPx * 72.f / 96.f;
    PlatformFont* font = GetPlatformFont(FreeTextMeasureFamily(FreeTextFontFamily(annot)), sizePt, style);

    int border = BorderWidth(annot);
    int textWidth = std::max(1, width - (int)ceilf(2.f * FreeTextPadding(border) * scale) - 2);
    int lineDy = std::max(1, PlatformFontMeasureText(font, StrL("Ag")).dy);
    int lines = 0;
    int start = 0;
    for (int i = 0; i <= len(text); i++) {
        if (i < len(text) && text.s[i] != '\n') {
            continue;
        }
        int n = i - start;
        if (n > 0 && text.s[i - 1] == '\r') {
            n--;
        }
        Size size = PlatformFontMeasureText(font, Str(text.s ? text.s + start : nullptr, n), textWidth);
        int wrapped = (int)lroundf((float)size.dy / (float)lineDy);
        // GDI may return an over-wide word even when measuring with wrapping.
        int extra = size.dx > textWidth ? (size.dx - 1) / textWidth : 0;
        lines += std::max(wrapped, 1) + extra;
        start = i + 1;
    }
    return FreeTextWrappedHeight(lines, textSize, border);
}

void ChipTextSizePicked(AnnotEditToolbarBase* tb, int size) {
    WindowTab* tab = tb->tab;
    Annotation* annot = tab ? tab->selectedAnnotation : nullptr;
    if (!AnnotationIsLive(annot) || annot != tb->annot) {
        return;
    }
    int oldSize = DefaultAppearanceTextSize(annot);
    if (oldSize == size) {
        return;
    }
    {
        EngineBase* engine = tab->GetEngine();
        EngineMupdfBeginOperation(engine, "Change text size");
        defer {
            EngineMupdfEndOperation(engine);
        };
        SetDefaultAppearanceTextSize(annot, size);
        Str text = Contents(annot);
        if (Type(annot) == AnnotationType::FreeText && text && size > (oldSize > 0 ? oldSize : 12)) {
            RectF box = GetRect(annot);
            // Measure at a fixed scale so the page height does not depend on zoom.
            constexpr float pixelsPerPoint = 4.f;
            int width = (int)ceilf(box.dx * pixelsPerPoint);
            float height = MeasureFreeTextHeight(annot, text, size, pixelsPerPoint, width);
            if (height > box.dy) {
                box.dy = height;
                SetRect(annot, box);
            }
        }
    }
    AnnotChanged(tab);
}

// tb->annot is non-owning. Save/reload frees the wrapper and only
// tab->selectedAnnotation is cleared in that path, so compare that first
// and never call AnnotationIsLive on tb->annot alone.
Annotation* LiveToolbarAnnot(AnnotEditToolbarBase* tb) {
    if (!tb || !tb->win) {
        return nullptr;
    }
    WindowTab* tab = tb->win->CurrentTab();
    Annotation* annot = tab ? tab->selectedAnnotation : nullptr;
    if (!annot || annot != tb->annot || tab != tb->tab) {
        return nullptr;
    }
    if (!AnnotationIsLive(annot)) {
        return nullptr;
    }
    return annot;
}

void DeleteAnnotationAndUpdateUI(WindowTab* tab, Annotation* annot) {
    if (!annot || !tab) {
        return;
    }
    Annotation* keepSelected = annot == tab->selectedAnnotation ? nullptr : tab->selectedAnnotation;

    // deleting the annotation being moved or resized (Delete mid-drag) ends that
    // gesture first; otherwise the drag goes on as a pan of the page
    MainWindow* win = tab->win;
    bool resizingIt = win && win->annotationBeingResized && annot == tab->selectedAnnotation;
    if (win && (win->annotationBeingDragged == annot || resizingIt)) {
        CancelDrag(win);
    }

    DeleteAnnotationFromUI(annot);
    RefreshAnnotationLists(tab);
    SetSelectedAnnotation(tab, keepSelected);
    if (IsMainWindowValidAndNotClosing(tab->win)) {
        MainWindowRerender(tab->win);
        ToolbarUpdateStateForWindow(tab->win, true);
    }
}

// GoToPage / canvas scroll for the current selection. Posted so holding
// arrows in the annot list can keep moving the caret (issue #6009). Find
// uses ScheduleRepaint, not MainWindowRerender, for the same reason.
void ShowSelectedAnnotationView(WindowTab* tab) {
    // the tab may have been closed (and freed) before this posted task ran
    MainWindow* win = FindMainWindowByTab(tab);
    if (!win) {
        return;
    }
    tab->pendingShowSelectedAnnotation = false;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    Annotation* annot = tab->selectedAnnotation;
    DisplayModel* dm = tab->AsFixed();
    if (AnnotationIsLive(annot) && dm) {
        int pageNo = annot->pageNo;
        int nPages = dm->PageCount();
        if (pageNo < 1 || pageNo > nPages) {
            logf("ShowSelectedAnnotationView: invalid pageNo=%d nPages=%d\n", pageNo, nPages);
        } else if (!dm->PageVisible(pageNo)) {
            dm->GoToPage(pageNo, true);
        }
    }
    ScheduleRepaint(win, 0);
    ToolbarUpdateStateForWindow(win, false);
}

void GoToAdjacentAnnotation(MainWindow* win, bool next) {
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    DisplayModel* dm = tab ? tab->AsFixed() : nullptr;
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (!EngineSupportsAnnotations(engine)) {
        return;
    }
    // continue from the selected annotation, unless the user scrolled away from
    // it. A posted ShowSelectedAnnotationView is still about to go to its page.
    Annotation* sel = tab->selectedAnnotation;
    if (!AnnotationIsLive(sel) || !(tab->pendingShowSelectedAnnotation || dm->PageVisible(sel->pageNo))) {
        sel = nullptr;
    }
    int nPages = dm->PageCount();
    int dir = next ? 1 : -1;
    int pageNo = sel ? sel->pageNo : dm->CurrentPageNo();
    if (pageNo < 1 || pageNo > nPages) {
        pageNo = 1;
    }
    // with no annotation to continue from, "previous" is before this page
    if (!sel && !next) {
        pageNo = pageNo > 1 ? pageNo - 1 : nPages;
    }
    // Load pages one at a time, only as far as the next annotation. The last
    // step is back on the first page, for the annotations on sel's other side.
    Vec<Annotation*> annots;
    for (int step = 0; step <= nPages; step++) {
        EngineMupdfGetPageAnnotations(engine, pageNo, annots);
        int n = len(annots);
        int i = next ? 0 : n - 1;
        if (step == 0 && sel) {
            int selIdx = VecFind(annots, sel);
            if (selIdx >= 0) {
                i = selIdx + dir;
            }
        }
        for (; i >= 0 && i < n; i += dir) {
            if (AnnotationIsLive(annots[i])) {
                // like picking it in the Annotations list: no property row over the text
                SetSelectedAnnotation(tab, annots[i], true);
                return;
            }
        }
        pageNo += dir;
        if (pageNo > nPages) {
            pageNo = 1;
        } else if (pageNo < 1) {
            pageNo = nPages;
        }
    }
    ShowTemporaryNotification(win, Tr("No annotations"));
}

void HideAnnotationTextPopupFor(MainWindow* win, Annotation* annot) {
    if (IsAnnotationTextPopupShownFor(win, annot)) {
        HideAnnotationTextPopup(win);
    }
}

void DeleteAnnotationFromUI(Annotation* annot) {
    if (!annot) {
        return;
    }
    DetachAnnotationFromEditors(annot);
    CancelFormFieldEditIfWidget(annot);
    for (MainWindow* win : gWindows) {
        if (win->annotationBeingDragged == annot) {
            EndPdfEditOperation(win);
            win->annotationBeingDragged = nullptr;
            win->annotationBeingResized = false;
        }
        if (win->annotationUnderCursor == annot) {
            win->annotationUnderCursor = nullptr;
            HideAnnotationHoverOverlay(win);
        }
        HideAnnotationTextPopupFor(win, annot);
        int nTabs = win->TabCount();
        for (int i = 0; i < nTabs; i++) {
            WindowTab* t = win->GetTab(i);
            if (t && t->selectedAnnotation == annot) {
                t->selectedAnnotation = nullptr;
                HideAnnotEditToolbar(win);
            }
        }
    }
    DeleteAnnotationWithoutUI(annot);
}

void RefreshAnnotationLists(WindowTab* tab) {
    if (!tab || !tab->win) {
        return;
    }
    StartLoadingAnnotationsForUi(tab);
    RefreshAnnotFilterAnnotations(tab->win);
    CommandPaletteOnAnnotationsChanged();
}

void RefreshEditAnnotationsAfterEngineChange(WindowTab* tab) {
    if (!tab || !tab->win) {
        return;
    }
    StartLoadingAnnotationsForUi(tab);
    RefreshAnnotFilterAnnotations(tab->win);
}

TempStr AnnotEditorLayoutResultTemp(int* exitCodeOut) {
    str::Builder out;
    auto finish = [&](Str msg, int code) -> TempStr {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };

    if (len(gWindows) == 0) {
        return finish(StrL("NOTREADY no-window"), 2);
    }
    MainWindow* win = gWindows[0];
    if (!win || !win->IsDocLoaded()) {
        return finish(StrL("NOTREADY no-doc"), 2);
    }
    WindowTab* tab = win->CurrentTab();
    if (!tab || !EngineSupportsAnnotations(tab->GetEngine())) {
        return finish(StrL("ERROR no-annot-engine"), 1);
    }

    StartLoadingAnnotationsForUi(tab);
    Vec<Annotation*> annots;
    EngineMupdfGetLoadedAnnotations(tab->GetEngine(), annots);
    int n = len(annots);
    out.Append(fmt("OK n=%d ignoreReload=%d reloadOnFocus=%d resizeRerenderPending=%d", n,
                   (int)tab->ignoreNextAutoReload, (int)tab->reloadOnFocus, (int)AnnotResizeRerenderPending(win)));
    Annotation* annot = tab->selectedAnnotation;
    DisplayModel* dm = tab->AsFixed();
    if (annot && dm) {
        Rect annotRect = CanvasToFramePx(win, dm->CvtToScreen(annot->pageNo, GetRect(annot)));
        out.Append(fmt(" annotType=%d annotRect=%d,%d,%d,%d canResize=%d", (int)annot->type, annotRect.x, annotRect.y,
                       annotRect.dx, annotRect.dy, (int)AnnotationCanBeResized(annot->type)));
        // the outline the pointer is dragging while the annotation itself is
        // left alone; empty unless an outline-only resize is in progress
        Rect outline;
        if (win->annotationBeingResized && win->annotationResizeOutlineOnly) {
            outline = CanvasToFramePx(win, dm->CvtToScreen(annot->pageNo, win->annotationResizePreviewRect));
        }
        out.Append(fmt(" resizeOutline=%d,%d,%d,%d", outline.x, outline.y, outline.dx, outline.dy));
        out.Append(fmt(" color=%s interiorColor=%s opacity=%d", ColorDumpTemp(GetColor(annot)),
                       ColorDumpTemp(InteriorColor(annot)), Opacity(annot)));
        // last on the line: the contents can hold anything, including spaces
        out.Append(fmt(" contents=%s", Contents(annot)));
    }
    return finish({}, 0);
}

// a color from the drop-down of the chip that was clicked last; its alpha is
// the annotation's opacity, kColorUnset means no color at all
void ChipColorPicked(AnnotEditToolbarBase* tb, Color col) {
    WindowTab* tab = tb ? tb->tab : nullptr;
    if (!tab || !IsMainWindowValidAndNotClosing(tab->win) || !VecContains(tab->win->Tabs(), tab)) {
        return;
    }
    Annotation* annot = tab->selectedAnnotation;
    if (!AnnotationIsLive(annot) || annot != tb->annot) {
        return;
    }
    AnnotationType type = Type(annot);
    bool isNone = (col == kColorUnset);
    PdfColor pdfCol = isNone ? 0 : WinToPdfColor(col);
    u8 opacity = isNone ? 0 : PdfColorAlpha(pdfCol);
    bool setsOpacity = !isNone && AnnotationSupportsOpacity(type);
    // a color and its opacity: one undo step
    EngineBase* engine = tab->GetEngine();
    EngineMupdfBeginOperation(engine, "Set color");
    defer {
        EngineMupdfEndOperation(engine);
    };
    switch (ChipColorKind(tb)) {
        case AnnotEditKind::Color:
            // SetColor() takes the opacity from the color's alpha
            SetColor(annot, setsOpacity ? pdfCol : OpaquePdfColor(pdfCol));
            break;
        case AnnotEditKind::InteriorColor:
            // /IC has no alpha of its own, the annotation's opacity covers it
            SetInteriorColor(annot, OpaquePdfColor(pdfCol));
            if (setsOpacity) {
                SetOpacity(annot, opacity);
            }
            break;
        case AnnotEditKind::TextColor:
            SetDefaultAppearanceTextColor(annot, OpaquePdfColor(pdfCol));
            if (setsOpacity) {
                SetOpacity(annot, opacity);
            }
            break;
        default:
            return;
    }
    AnnotChanged(tab);
}

void PostedStartContentsEdit(MainWindow* win) {
    // the window may have been closed since this was posted
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    StartSelectedAnnotContentsEdit(win);
}

// --- the marker of text markup ----------------------------------------------

// A highlight (underline, ...) marks runs of text. Its marker hugs them, the
// outline of its per-line rects, instead of boxing its bounding rect:
//
//          +-------------+
//   +------+ ... line 1  |      quads: [    ####]
//   | line 2             |             [########]
//   | line 3   +---------+             [####    ]
//   +----------+

// above this many lines the marker is a box per line, not one outline
constexpr int kMaxMarkOutlineRects = 64;

// the gap between two lines (their leading) closes, so the lines' outline is
// one shape at any zoom
static void CloseMarkLineGaps(Vec<RectF>& lines) {
    int n = len(lines);
    for (int i = 0; i < n; i++) {
        RectF& r = lines[i];
        float next = 0;
        for (int j = 0; j < n; j++) {
            RectF o = lines[j];
            float gap = o.y - r.Bottom();
            bool overlapsX = o.x < r.Right() && r.x < o.Right();
            if (j == i || !overlapsX || gap <= 0 || gap > std::min(r.dy, o.dy) / 2) {
                continue;
            }
            if (next == 0 || o.y < next) {
                next = o.y;
            }
        }
        if (next > 0) {
            r.dy = next - r.y;
        }
    }
}

// Reading the quads takes the document lock, so the lines of the few
// annotations being marked (hover, selection, context menu) are kept until
// the annotation moves.
struct MarkLinesCacheEntry {
    Annotation* annot = nullptr;
    int pageNo = 0;
    RectF bounds;
    Vec<RectF> lines;
};
static MarkLinesCacheEntry gMarkLinesCache[4];
static int gMarkLinesCacheNext = 0;

static const Vec<RectF>& MarkLinesOf(Annotation* annot) {
    for (MarkLinesCacheEntry& e : gMarkLinesCache) {
        if (e.annot == annot && e.pageNo == annot->pageNo && e.bounds == annot->bounds) {
            return e.lines;
        }
    }
    MarkLinesCacheEntry& e = gMarkLinesCache[gMarkLinesCacheNext];
    gMarkLinesCacheNext = (gMarkLinesCacheNext + 1) % (int)dimof(gMarkLinesCache);
    e.annot = annot;
    e.pageNo = annot->pageNo;
    e.bounds = annot->bounds;
    e.lines = GetQuadPointsAsRect(annot);
    CloseMarkLineGaps(e.lines);
    return e.lines;
}

static bool MarkOverlapX(Rect a, Rect b) {
    return a.x < b.Right() && b.x < a.Right();
}

static bool MarkOverlapY(Rect a, Rect b) {
    return a.y < b.Bottom() && b.y < a.Bottom();
}

// Lines that meet (CloseMarkLineGaps closed the leading between them) stay
// flush; only the outer sides are padded. Padding every line would push each
// one's edge into the text of its neighbor. Rotated pages turn lines into
// columns, so both axes are looked at.
static void PadMarkLines(Vec<Rect>& rects, int pad) {
    int n = len(rects);
    // rounding to pixels can leave a 1 px seam or overlap: close it
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) {
            Rect& a = rects[i];
            Rect b = rects[j];
            if (i == j) {
                continue;
            }
            if (MarkOverlapX(a, b) && std::abs(a.Bottom() - b.y) <= 1) {
                a.dy = b.y - a.y;
            }
            if (MarkOverlapY(a, b) && std::abs(a.Right() - b.x) <= 1) {
                a.dx = b.x - a.x;
            }
        }
    }
    Vec<Rect> src = rects;
    for (int i = 0; i < n; i++) {
        Rect r = src[i];
        bool top = false;
        bool bottom = false;
        bool left = false;
        bool right = false;
        for (int j = 0; j < n; j++) {
            Rect o = src[j];
            if (j == i) {
                continue;
            }
            top = top || (MarkOverlapX(r, o) && o.Bottom() == r.y);
            bottom = bottom || (MarkOverlapX(r, o) && o.y == r.Bottom());
            left = left || (MarkOverlapY(r, o) && o.Right() == r.x);
            right = right || (MarkOverlapY(r, o) && o.x == r.Right());
        }
        int padTop = top ? 0 : pad;
        int padBottom = bottom ? 0 : pad;
        int padLeft = left ? 0 : pad;
        int padRight = right ? 0 : pad;
        rects[i] = Rect(r.x - padLeft, r.y - padTop, r.dx + padLeft + padRight, r.dy + padTop + padBottom);
    }
}

void AnnotMarkRects(DisplayModel* dm, Annotation* annot, Vec<Rect>& out) {
    if (!dm || !AnnotationIsLive(annot)) {
        return;
    }
    int pad = DisplayModel::kAnnotMarkPadding;
    if (AnnotationIsTextMarkup(annot->type)) {
        Vec<Rect> lines;
        for (RectF line : MarkLinesOf(annot)) {
            VecAppend(lines, dm->CvtToScreen(annot->pageNo, line));
        }
        PadMarkLines(lines, pad);
        for (Rect r : lines) {
            VecAppend(out, r);
        }
        if (len(out) > 0) {
            return;
        }
    }
    Rect r = dm->CvtToScreen(annot->pageNo, GetRect(annot));
    r.Inflate(pad, pad);
    VecAppend(out, r);
}

// sorted, without duplicates
static void AddMarkCoord(Vec<int>& v, int c) {
    int i = 0;
    while (i < len(v) && v[i] < c) {
        i++;
    }
    if (i < len(v) && v[i] == c) {
        return;
    }
    VecInsertAt(v, i, c);
}

// The rects' edges cut the plane into a grid; an outline segment is where a
// covered cell meets an uncovered one.
bool AnnotMarkOutline(const Vec<Rect>& rects, Vec<Rect>& segs) {
    int n = len(rects);
    if (n <= 1 || n > kMaxMarkOutlineRects) {
        return false;
    }
    Vec<int> xs;
    Vec<int> ys;
    for (Rect r : rects) {
        AddMarkCoord(xs, r.x);
        AddMarkCoord(xs, r.Right());
        AddMarkCoord(ys, r.y);
        AddMarkCoord(ys, r.Bottom());
    }
    int nx = len(xs) - 1;
    int ny = len(ys) - 1;
    if (nx <= 0 || ny <= 0) {
        return false;
    }
    Vec<u8> covered;
    u8* cells = VecAppendBlanks(covered, nx * ny);
    if (!cells) {
        return false;
    }
    memset(cells, 0, (size_t)nx * (size_t)ny);
    for (Rect r : rects) {
        int x0 = VecFind(xs, r.x);
        int x1 = VecFind(xs, r.Right());
        int y0 = VecFind(ys, r.y);
        int y1 = VecFind(ys, r.Bottom());
        for (int j = y0; j < y1; j++) {
            for (int i = x0; i < x1; i++) {
                covered[j * nx + i] = 1;
            }
        }
    }
    auto cov = [&](int i, int j) -> bool { return i >= 0 && j >= 0 && i < nx && j < ny && covered[j * nx + i]; };

    // horizontal: between cell rows j - 1 and j, runs of differing cells
    for (int j = 0; j <= ny; j++) {
        int start = -1;
        for (int i = 0; i <= nx; i++) {
            bool edge = i < nx && cov(i, j - 1) != cov(i, j);
            if (edge && start < 0) {
                start = i;
            }
            if (!edge && start >= 0) {
                VecAppend(segs, Rect(xs[start], ys[j], xs[i] - xs[start], 0));
                start = -1;
            }
        }
    }
    // vertical: between cell columns i - 1 and i
    for (int i = 0; i <= nx; i++) {
        int start = -1;
        for (int j = 0; j <= ny; j++) {
            bool edge = j < ny && cov(i - 1, j) != cov(i, j);
            if (edge && start < 0) {
                start = j;
            }
            if (!edge && start >= 0) {
                VecAppend(segs, Rect(xs[i], ys[start], 0, ys[j] - ys[start]));
                start = -1;
            }
        }
    }
    return true;
}

// the right-clicked element is text markup's comment: its marker hugs the lines
Annotation* ContextMenuMarkAnnot(Annotation* annot, RectF elRect, int elPageNo) {
    if (!AnnotationIsLive(annot) || !AnnotationIsTextMarkup(annot->type) || annot->pageNo != elPageNo) {
        return nullptr;
    }
    // the element is the annotation's own (a comment), not a link inside it
    RectF ar = GetRect(annot);
    bool same = elRect.Contains(PointF(ar.x + ar.dx / 2, ar.y + ar.dy / 2)) &&
                ar.Contains(PointF(elRect.x + elRect.dx / 2, elRect.y + elRect.dy / 2));
    return same ? annot : nullptr;
}

// -dbg-control TestAnnotMark: ["selected"] the selected annotation's marker
// as painted: its rects and the outline segments
TempStr AnnotMarkTestTemp(MainWindow* win, Str kind) {
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    if (!dm || !tab) {
        return str::DupTemp(StrL("no-document\n"));
    }
    Annotation* annot = nullptr;
    if (str::Eq(kind, StrL("selected"))) {
        annot = tab->selectedAnnotation;
    } else if (str::Eq(kind, StrL("menu"))) {
        annot = win->contextMenuHighlightAnnot;
    }
    Vec<Rect> rects;
    Vec<Rect> segs;
    if (annot && dm->PageVisible(annot->pageNo)) {
        AnnotMarkRects(dm, annot, rects);
    }
    bool outline = AnnotMarkOutline(rects, segs);
    str::Builder out;
    out.Append(fmt("rects=%d outline=%d segs=%d\n", len(rects), outline ? 1 : 0, len(segs)));
    for (Rect r : rects) {
        out.Append(fmt("rect=%d,%d,%d,%d\n", r.x, r.y, r.dx, r.dy));
    }
    for (Rect r : segs) {
        out.Append(fmt("seg=%d,%d,%d,%d\n", r.x, r.y, r.dx, r.dy));
    }
    return ToStrTemp(out);
}

// --- Add Comment ------------------------------------------------------------

// the window whose posted comment edit should leave Edit PDF when it ends
static MainWindow* gCommentLeavesEditPdf = nullptr;

static void PostedLeaveEditPdf(MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win) || IsEditingAnnotContents(win)) {
        return;
    }
    if (win->pdfAnnotationsToolbarEnabled) {
        TogglePdfAnnotationsToolbar(win);
    }
}

static void PostedStartCommentEdit(MainWindow* win) {
    bool leave = gCommentLeavesEditPdf == win;
    gCommentLeavesEditPdf = nullptr;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    StartSelectedAnnotContentsEdit(win);
    // free text is edited on the page, not in the comment editor: it stays
    // in Edit PDF
    win->leaveEditPdfAfterContentsEdit = leave && IsEditingAnnotContents(win);
}

// posted: the property row with the editor shows up once Edit PDF has laid out
void PostCommentEdit(MainWindow* win, bool leaveEditPdf) {
    if (!win) {
        return;
    }
    gCommentLeavesEditPdf = leaveEditPdf ? win : nullptr;
    PostForWindow(win, PostedStartCommentEdit, "StartCommentEdit");
}

// CmdAddComment on an annotation: its comment editor. Edit PDF comes up for it
// and goes away again if it wasn't on.
void AddCommentToAnnotation(MainWindow* win, Annotation* annot) {
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    if (!tab || !AnnotationIsLive(annot) || annot->type == AnnotationType::Widget) {
        return;
    }
    bool wasOn = win->pdfAnnotationsToolbarEnabled;
    EnablePdfAnnotationsToolbar(win);
    SetSelectedAnnotation(tab, annot);
    PostCommentEdit(win, !wasOn);
}

void AnnotContentsEditEnded(MainWindow* win) {
    // the comment under the pointer may be new or gone
    CommentHoverForget(win);
    if (!win || !win->leaveEditPdfAfterContentsEdit) {
        return;
    }
    win->leaveEditPdfAfterContentsEdit = false;
    PostForWindow(win, PostedLeaveEditPdf, "LeaveEditPdf");
}

// --- the card of a hovered comment ----------------------------------------

// a pause before the card shows, so sweeping across a page shows none, and a
// grace after leaving, so the pointer can reach the card's buttons
constexpr int kCommentHoverShowMs = 400;
constexpr int kCommentHoverHideMs = 300;

struct CommentHover {
    // the hovered annotation waiting out kCommentHoverShowMs
    Annotation* pending = nullptr;
    int showMs = 0;
    int hideMs = kCommentHoverHideMs;
    // closed while hovered: not shown again until the pointer leaves it
    Annotation* dismissed = nullptr;
    // whether `checked` has a comment; reading it takes the document lock, so
    // it is read once per hover rather than on every move or tick
    Annotation* checked = nullptr;
    bool checkedHasText = false;
};

// tests: the annotation the pointer pretends to rest on. Real (and synthetic)
// mouse moves would overwrite annotationUnderCursor while a test waits.
static bool gTestHoverPinned = false;
static Annotation* gTestHoverAnnot = nullptr;

static Annotation* HoveredAnnot(MainWindow* win) {
    return gTestHoverPinned ? gTestHoverAnnot : win->annotationUnderCursor;
}

// the pointer is on the card: it stays. Not while a test pins the hover, as
// the real cursor may be anywhere.
static bool IsPointerOnCard(MainWindow* win) {
    return !gTestHoverPinned && IsMouseOverAnnotationTextPopup(win);
}

static CommentHover* GetCommentHover(MainWindow* win) {
    if (!win->commentHover) {
        win->commentHover = new CommentHover();
    }
    return win->commentHover;
}

// Edit PDF: the selected annotation has its property row and comment editor,
// so no card goes on top of them
static bool IsCommentCardBlocked(MainWindow* win, Annotation* annot) {
    if (win->mouseAction != MouseAction::None || win->InPresentation() || IsEditingAnnotContents(win)) {
        return true;
    }
    WindowTab* tab = win->CurrentTab();
    return win->pdfAnnotationsToolbarEnabled && tab && annot == tab->selectedAnnotation;
}

// text markup with a comment, in or out of Edit PDF (where it then gets this
// card instead of the metadata card)
bool IsCommentHoverTarget(MainWindow* win, Annotation* annot) {
    if (!win || !annot || !win->AsFixed() || !AnnotationIsTextMarkup(annot->type) || !AnnotationIsLive(annot)) {
        return false;
    }
    if (IsCommentCardBlocked(win, annot)) {
        return false;
    }
    CommentHover* h = GetCommentHover(win);
    if (h->checked != annot) {
        h->checked = annot;
        h->checkedHasText = AnnotationHasText(annot);
    }
    return h->checkedHasText;
}

// The annotation under the pointer shows its own card, so nothing else may pop
// up there (the citation preview of the text below it).
bool AnnotationTakesHover(MainWindow* win) {
    return IsCommentHoverTarget(win, win->annotationUnderCursor) || IsAnnotationHoverOverlayVisible(win);
}

bool CommentHoverNeedsTick(MainWindow* win) {
    if (!win) {
        return false;
    }
    CommentHover* h = win->commentHover;
    if (h && h->pending) {
        return true;
    }
    return IsAnnotationTextPopupFromHover(win) || IsCommentHoverTarget(win, HoveredAnnot(win));
}

void CommentHoverTick(MainWindow* win, int elapsedMs) {
    if (!win) {
        return;
    }
    Annotation* hovered = HoveredAnnot(win);
    Annotation* target = hovered;
    CommentHover* h = win->commentHover;
    if (!h && !target) {
        return;
    }
    if (!IsCommentHoverTarget(win, target)) {
        target = nullptr;
    }
    h = GetCommentHover(win);
    if (h->checked != hovered) {
        // left the markup: its comment is read again next time
        h->checked = nullptr;
    }
    if (h->dismissed != target) {
        h->dismissed = nullptr;
    }
    bool fromHover = IsAnnotationTextPopupFromHover(win);
    if (target) {
        h->hideMs = kCommentHoverHideMs;
        if (IsAnnotationTextPopupShownFor(win, target) || h->dismissed == target) {
            h->pending = nullptr;
            return;
        }
        // a card opened by a click stays until it is dismissed
        if (IsAnnotationTextPopupShown(win) && !fromHover) {
            return;
        }
        if (h->pending != target) {
            // from one hovered comment to the next: no second pause
            h->pending = target;
            h->showMs = fromHover ? 0 : kCommentHoverShowMs;
        } else {
            h->showMs -= elapsedMs;
        }
        if (h->showMs > 0) {
            return;
        }
        h->pending = nullptr;
        ShowAnnotationTextPopupFromHover(win, target);
        return;
    }
    h->pending = nullptr;
    if (!fromHover) {
        return;
    }
    // a drag, a presentation or the selection's editing UI hides it at once
    bool blocked = IsCommentCardBlocked(win, AnnotationTextPopupAnnot(win));
    if (!blocked && IsPointerOnCard(win)) {
        h->hideMs = kCommentHoverHideMs;
        return;
    }
    h->hideMs -= elapsedMs;
    if (!blocked && h->hideMs > 0) {
        return;
    }
    HideAnnotationTextPopup(win);
    // hidden by leaving, not by the user
    h->dismissed = nullptr;
}

void CommentHoverDismissed(MainWindow* win, Annotation* annot) {
    if (win && annot) {
        GetCommentHover(win)->dismissed = annot;
    }
}

void CommentHoverForget(MainWindow* win) {
    CommentHover* h = win ? win->commentHover : nullptr;
    if (h) {
        h->checked = nullptr;
        h->dismissed = nullptr;
    }
}

void DeleteCommentHover(MainWindow* win) {
    if (win) {
        delete win->commentHover;
        win->commentHover = nullptr;
    }
}

bool AnnotTextPopupHasSwatches(MainWindow* win) {
    Annotation* annot = AnnotationTextPopupAnnot(win);
    return annot && AnnotationIsTextMarkup(annot->type);
}

// the card's Edit: the comment editor of Edit PDF on the card's annotation
void AnnotTextPopupEdit(MainWindow* win) {
    Annotation* annot = AnnotationTextPopupAnnot(win);
    if (!AnnotationIsLive(annot)) {
        return;
    }
    HideAnnotationTextPopup(win);
    CommentHoverDismissed(win, annot);
    AddCommentToAnnotation(win, annot);
}

// recolor the card's markup with a preset as one undo step; its opacity stays
bool AnnotTextPopupSetColor(MainWindow* win, int presetIdx) {
    Annotation* annot = AnnotationTextPopupAnnot(win);
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    if (!tab || !AnnotTextPopupHasSwatches(win) || !AnnotationIsLive(annot)) {
        return false;
    }
    Vec<Color> colors;
    AnnotPresetColors(CmdCreateAnnotHighlight, colors);
    if (presetIdx < 0 || presetIdx >= len(colors)) {
        return false;
    }
    PdfColor prev = GetColor(annot);
    u8 alpha = (prev == (PdfColor)kColorUnset || prev == 0) ? 0xff : PdfColorAlpha(prev);
    Color c = colors[presetIdx];
    PdfColor col = MkPdfColor(GetRed(c), GetGreen(c), GetBlue(c), alpha);
    EngineBase* engine = tab->GetEngine();
    EngineMupdfBeginOperation(engine, "Set color");
    bool changed = SetColor(annot, col);
    EngineMupdfEndOperation(engine);
    if (changed) {
        AnnotChanged(tab);
        AnnotTextPopupColorChanged(win);
    }
    return true;
}

// -dbg-control TestCommentHover: ["hover"] pretends the pointer rests on the
// document's first commented text markup, ["leave"] that it left,
// ["edit"], ["color", idx] and ["close"] use the card, ["unpin"] hands the
// hover back to the real pointer; then the card's state
TempStr CommentHoverTestTemp(MainWindow* win, Str action, Str arg) {
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    if (!dm || !tab) {
        return str::DupTemp(StrL("no-document\n"));
    }
    if (str::Eq(action, StrL("hover"))) {
        Annotation* found = nullptr;
        Vec<Annotation*> annots;
        EngineGetAnnotations(tab->GetEngine(), annots);
        for (Annotation* a : annots) {
            if (AnnotationIsTextMarkup(a->type) && AnnotationHasText(a)) {
                found = a;
                break;
            }
        }
        gTestHoverPinned = true;
        gTestHoverAnnot = found;
        CommentHoverArmTimer(win);
    } else if (str::Eq(action, StrL("leave"))) {
        gTestHoverPinned = true;
        gTestHoverAnnot = nullptr;
        CommentHoverArmTimer(win);
    } else if (str::Eq(action, StrL("unpin"))) {
        // the real pointer drives it again
        gTestHoverPinned = false;
        gTestHoverAnnot = nullptr;
    } else if (str::Eq(action, StrL("edit"))) {
        AnnotTextPopupEdit(win);
    } else if (str::Eq(action, StrL("color"))) {
        int idx = -1;
        str::Parse(arg, "%d", &idx);
        AnnotTextPopupSetColor(win, idx);
    } else if (str::Eq(action, StrL("close"))) {
        Annotation* annot = AnnotationTextPopupAnnot(win);
        HideAnnotationTextPopup(win);
        CommentHoverDismissed(win, annot);
    }
    Annotation* annot = AnnotationTextPopupAnnot(win);
    bool live = AnnotationIsLive(annot);
    Color col = live ? PdfToWinColor(GetColor(annot)) : 0;
    return fmt("shown=%d hover=%d swatches=%d color=%02x%02x%02x editPdf=%d editing=%d overlay=%d contents=%s\n",
               IsAnnotationTextPopupShown(win) ? 1 : 0, IsAnnotationTextPopupFromHover(win) ? 1 : 0,
               AnnotTextPopupHasSwatches(win) ? 1 : 0, GetRed(col), GetGreen(col), GetBlue(col),
               win->pdfAnnotationsToolbarEnabled ? 1 : 0, IsEditingAnnotContents(win) ? 1 : 0,
               IsAnnotationHoverOverlayVisible(win) ? 1 : 0, live ? Contents(annot) : Str{});
}

// -dbg-control TestCommentEdit: ["state"], ["accept", text] (types it and
// accepts) or ["cancel"], then the comment editor's state
TempStr CommentEditTestTemp(MainWindow* win, Str action, Str text) {
    if (!win) {
        return str::DupTemp(StrL("no-window\n"));
    }
    if (str::Eq(action, StrL("accept")) && IsEditingAnnotContents(win)) {
        SetAnnotContentsEditTextForTest(win, text);
        EndAnnotContentsEdit(true);
    } else if (str::Eq(action, StrL("cancel"))) {
        EndAnnotContentsEdit(false);
    }
    WindowTab* tab = win->CurrentTab();
    Annotation* sel = tab ? tab->selectedAnnotation : nullptr;
    bool live = AnnotationIsLive(sel);
    return fmt("editing=%d editPdf=%d leave=%d selected=%d contents=%s\n", IsEditingAnnotContents(win) ? 1 : 0,
               win->pdfAnnotationsToolbarEnabled ? 1 : 0, win->leaveEditPdfAfterContentsEdit ? 1 : 0, live ? 1 : 0,
               live ? Contents(sel) : Str{});
}
