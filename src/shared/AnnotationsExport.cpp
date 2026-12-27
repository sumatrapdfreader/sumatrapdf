/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// A PDF's annotations as rows (page, type, marked text, note, author, ...),
// and those rows as Markdown or CSV: `SumatraPDF cli annotations` and the
// Export Annotations command.

#include "base/Base.h"
#include "base/GuessFileType.h"
#include "gui/UIModels.h"

#include "DocProperties.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "Annotation.h"
#include "AnnotationsExport.h"

#include <time.h>

static TempStr HexColorTemp(PdfColor c) {
    if (c == 0 || c == (PdfColor)kColorUnset) {
        return {};
    }
    u8 r, g, b, a;
    UnpackPdfColor(c, r, g, b, a);
    return fmt("#%02x%02x%02x", r, g, b);
}

static TempStr IsoTimeTemp(time_t t) {
    if (t <= 0) {
        return {};
    }
    struct tm tmv;
#if OS_WIN
    gmtime_s(&tmv, &t);
#else
    gmtime_r(&t, &tmv);
#endif
    return fmt("%04d-%02d-%02dT%02d:%02d:%02dZ", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour,
               tmv.tm_min, tmv.tm_sec);
}

// highlight, underline, squiggly or strike-out: marks text
bool IsTextMarkupAnnot(AnnotationType tp) {
    return tp == AnnotationType::Highlight || tp == AnnotationType::Underline || tp == AnnotationType::Squiggly ||
           tp == AnnotationType::StrikeOut;
}

// the page text a highlight (underline, ...) is over: the characters whose
// box's center is in one of its quads
static TempStr MarkedTextTemp(const PageText& pt, const Vec<RectF>& quads) {
    str::Builder out;
    const u8* p = (const u8*)pt.text.s;
    const u8* end = p + len(pt.text);
    for (int i = 0; i < pt.nCodepoints && p < end; i++) {
        int n = utf8RuneLen(p);
        if (n < 1 || p + n > end) {
            n = 1;
        }
        Rect c = pt.coords ? pt.coords[i] : Rect();
        PointF center((float)c.x + (float)c.dx / 2, (float)c.y + (float)c.dy / 2);
        for (const RectF& q : quads) {
            if (q.Contains(center)) {
                out.Append(Str((const char*)p, n));
                break;
            }
        }
        p += n;
    }
    TempStr res = ToStrTemp(out);
    return str::ReplaceTemp(res, StrL("\n"), StrL(" "));
}

// The page text a highlight (underline, ...) is over, for the Annotations
// window's rows: read from the engine's page text cache on first use and kept
// on the annotation. Empty for other types.
Str AnnotMarkedText(Annotation* annot) {
    if (!annot || !annot->engine || !IsTextMarkupAnnot(Type(annot))) {
        return {};
    }
    RectF rect = GetRect(annot);
    if (annot->markedTextLoaded && annot->markedTextRect == rect) {
        return annot->markedText;
    }
    PageText pt{};
    int n = 0;
    Rect* coords = nullptr;
    EngineBase* engine = AnnotationEngine(annot);
    pt.text = engine->GetTextForPage(PageNo(annot), &n, &coords);
    pt.nCodepoints = n;
    pt.coords = coords;
    TempStr marked = str::NormalizeWSTemp(MarkedTextTemp(pt, GetQuadPointsAsRect(annot)));
    str::ReplaceWithCopy(&annot->markedText, marked);
    annot->markedTextRect = rect;
    annot->markedTextLoaded = true;
    return annot->markedText;
}

// What an Annotations window row shows after the type: the comment, or for
// a highlight (underline, ...) with no comment the text it marks, in quotes
static TempStr AnnotListTextTemp(Annotation* annot) {
    Str contents = Contents(annot);
    if (!str::IsEmptyOrWhiteSpace(contents)) {
        return str::DupTemp(contents);
    }
    Str marked = AnnotMarkedText(annot);
    if (len(marked) == 0) {
        return {};
    }
    return fmt("\"%s\"", marked);
}

TempStr AnnotListRowTextTemp(Annotation* annot) {
    TempStr text = AnnotListTextTemp(annot);
    ReviewStatus status = GetReviewStatus(annot);
    if (status == ReviewStatus::None) return text;
    return fmt("[%s] %s", ReviewLabel(status), text);
}

// The annotations on pages, in page order. Popups (another annotation's note
// window) and widgets (form fields) are left out. The engine must stay open
// while rows are used.
void CollectAnnotRows(EngineBase* engine, const Vec<int>& pages, Vec<AnnotRow>& rows) {
    for (int pageNo : pages) {
        EngineMupdfLoadAnnotsForPage(engine, pageNo);
    }
    Vec<Annotation*> annots;
    EngineMupdfGetLoadedAnnotations(engine, annots);
    for (int pageNo : pages) {
        PageText pt{};
        bool haveText = false;
        for (Annotation* a : annots) {
            if (PageNo(a) != pageNo) {
                continue;
            }
            AnnotationType tp = Type(a);
            if (tp == AnnotationType::Popup || tp == AnnotationType::Widget) {
                continue;
            }
            AnnotRow row;
            row.annot = a;
            row.status = GetReviewStatus(a);
            row.pageNo = pageNo;
            row.type = tp;
            row.rect = GetRect(a);
            if (IsTextMarkupAnnot(tp)) {
                if (!haveText) {
                    pt = engine->ExtractPageText(pageNo);
                    haveText = true;
                }
                row.marked = MarkedTextTemp(pt, GetQuadPointsAsRect(a));
            }
            row.contents = Contents(a);
            row.author = Author(a);
            row.color = HexColorTemp(GetColor(a));
            row.modified = IsoTimeTemp(ModificationDate(a));
            VecAppend(rows, row);
        }
        if (haveText) {
            FreePageText(&pt);
        }
    }
}

static TempStr OneLineTemp(Str s) {
    TempStr res = str::ReplaceTemp(s, StrL("\r\n"), StrL(" "));
    return str::ReplaceTemp(res, StrL("\n"), StrL(" "));
}

// "# Annotations in doc.pdf", a "## Page N" per page, a line per annotation:
// - **Highlight**: "the marked text" note (author, 2026-11-22)
TempStr AnnotationsMarkdownTemp(const Vec<AnnotRow>& rows, Str docName) {
    str::Builder out;
    out.Append(fmt("# Annotations in %s\n", docName));
    int lastPage = 0;
    for (const AnnotRow& r : rows) {
        if (r.pageNo != lastPage) {
            out.Append(fmt("\n## Page %d\n\n", r.pageNo));
            lastPage = r.pageNo;
        }
        out.Append(fmt("- **%s**", AnnotationTypeName(r.type)));
        if (r.status != ReviewStatus::None) out.Append(fmt(" [%s]", ReviewLabel(r.status)));
        if (len(r.marked) > 0) {
            out.Append(fmt(": \"%s\"", r.marked));
        }
        if (len(r.contents) > 0) {
            out.Append(fmt("%s %s", len(r.marked) > 0 ? StrL("") : StrL(":"), OneLineTemp(r.contents)));
        }
        Str when = len(r.modified) >= 10 ? Str(r.modified.s, 10) : Str{};
        if (len(r.author) > 0 && len(when) > 0) {
            out.Append(fmt(" *(%s, %s)*", r.author, when));
        } else if (len(r.author) > 0 || len(when) > 0) {
            out.Append(fmt(" *(%s)*", len(r.author) > 0 ? r.author : when));
        }
        out.Append(StrL("\n"));
    }
    if (len(rows) == 0) {
        out.Append(StrL("\nNo annotations.\n"));
    }
    return ToStrTemp(out);
}

// a CSV field: quoted when it has a comma, quote or line break (RFC 4180)
static void AppendCsvField(str::Builder& out, Str s) {
    bool quote = str::ContainsChar(s, ',') || str::ContainsChar(s, '"') || str::ContainsChar(s, '\n') ||
                 str::ContainsChar(s, '\r');
    if (!quote) {
        out.Append(s);
        return;
    }
    out.AppendChar('"');
    out.Append(str::ReplaceTemp(s, StrL("\""), StrL("\"\"")));
    out.AppendChar('"');
}

// page,type,text,note,author,color,modified; UTF-8 with a BOM, so Excel
// reads it as UTF-8
TempStr AnnotationsCsvTemp(const Vec<AnnotRow>& rows) {
    str::Builder out;
    bool statuses = false;
    for (const auto& row : rows)
        if (row.status != ReviewStatus::None) statuses = true;
    out.Append(StrL("\xEF\xBB\xBFpage,type,text,note,author,color,modified"));
    if (statuses) out.Append(StrL(",status"));
    out.Append(StrL("\r\n"));
    for (const AnnotRow& r : rows) {
        out.Append(fmt("%d,", r.pageNo));
        AppendCsvField(out, AnnotationTypeName(r.type));
        out.AppendChar(',');
        AppendCsvField(out, r.marked);
        out.AppendChar(',');
        AppendCsvField(out, r.contents);
        out.AppendChar(',');
        AppendCsvField(out, r.author);
        out.AppendChar(',');
        AppendCsvField(out, r.color);
        out.AppendChar(',');
        AppendCsvField(out, r.modified);
        if (statuses) {
            out.AppendChar(',');
            AppendCsvField(out, ReviewLabel(r.status));
        }
        out.Append(StrL("\r\n"));
    }
    return ToStrTemp(out);
}

void OrderReviewRows(Vec<AnnotRow>& rows, int sort, bool descending, int filter) {
    if (filter) {
        int n = 0;
        for (auto& row : rows)
            if ((int)row.status + 1 == filter) rows[n++] = row;
        VecResize(rows, n);
    }
    if (len(rows) < 2 || (!sort && !descending)) return;
    if (sort == 3)
        for (auto& row : rows) row.modified = IsoTimeTemp(ModificationDate(row.annot));
    std::stable_sort(rows.begin(), rows.end(), [&](const AnnotRow& a, const AnnotRow& b) {
        int cmp = 0;
        switch (sort) {
            case 1:
                cmp = str::CmpI(AnnotationTypeName(a.type), AnnotationTypeName(b.type));
                break;
            case 2:
                cmp = str::CmpI(a.author, b.author);
                break;
            case 3:
                cmp = str::Cmp(a.modified, b.modified);
                break;
            case 4:
                cmp = (int)a.status - (int)b.status;
                break;
        }
        if (!cmp) cmp = a.pageNo - b.pageNo;
        return descending ? cmp > 0 : cmp < 0;
    });
}

static void AppendReportText(str::Builder& out, Str text) {
    for (int i = 0; i < len(text); i++) {
        char c = text.s[i];
        if (c == '<')
            out.Append(StrL("&lt;"));
        else if (c == '>')
            out.Append(StrL("&gt;"));
        else if (c == '&')
            out.Append(StrL("&amp;"));
        else if (c == '\n')
            out.Append(StrL("<br>"));
        else if (c != '\r')
            out.AppendChar(c);
    }
}

TempStr AnnotationReportHtmlTemp(const Vec<AnnotRow>& rows, Str docName) {
    str::Builder out;
    out.Append(StrL("<html><body><h1>"));
    AppendReportText(out, docName);
    out.Append(fmt("</h1><p>Annotations: %d</p>", len(rows)));
    for (auto& row : rows) {
        out.Append(fmt("<div><b>Page %d &nbsp; ", row.pageNo));
        AppendReportText(out, AnnotationTypeName(row.type));
        out.Append(StrL("</b> &nbsp; "));
        AppendReportText(out, ReviewLabel(row.status));
        if (len(row.author)) {
            out.Append(StrL(" &nbsp; "));
            AppendReportText(out, row.author);
        }
        if (len(row.modified)) {
            out.Append(StrL(" &nbsp; "));
            AppendReportText(out, row.modified);
        }
        if (len(row.marked)) {
            out.Append(StrL("<p><i>"));
            AppendReportText(out, row.marked);
            out.Append(StrL("</i></p>"));
        }
        if (len(row.contents)) {
            out.Append(StrL("<p>"));
            AppendReportText(out, row.contents);
            out.Append(StrL("</p>"));
        }
        out.Append(StrL("</div>"));
    }
    out.Append(StrL("</body></html>"));
    return ToStrTemp(out);
}
