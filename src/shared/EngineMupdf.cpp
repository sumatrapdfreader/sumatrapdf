/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Archive.h"
#if defined(SUMATRA_NG)
#if OS_WIN
#include "base/ScopedWin.h"
#endif
#else
#include "base/AutoWin.h"
#endif
#include "base/File.h"
#include "base/GuessFileType.h"
#include "base/Pixmap.h"
#if OS_WIN
#include "base/Win.h"
#else
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#endif
#include "base/Timer.h"
#include "base/UITask.h"

extern "C" {
#include <mupdf/pdf.h>
float sumatra_ocr_rotation(fz_context*, const fz_pixmap*, int allocatorActive);
#include "mupdf/pades-revisions.h"
#include "mupdf/ofd-seal.h"
#include "mupdf/ofd.h"
#include "mupdf/docx.h"
#if OS_WIN
#include "mupdf/pkcs7-windows.h"
#elif OS_DARWIN
#include "mupdf/pkcs7_mac.h"
#elif defined(SUMATRA_HAVE_OPENSSL)
#include "mupdf/helpers/pkcs7-openssl.h"
#endif
#include "../../ext/mupdf/source/fitz/color-imp.h"
}

#include "Annotation.h"
#include "DocProperties.h"
#include "EmbeddedResources.h"
#include "gui/UIModels.h"
#include "EngineBase.h"
#include "PdfDarkMode.h"
#include "EngineAll.h"
#include "EutlTrust.h"
#include "EbookBase.h"
#include "EbookDoc.h"
#include "Settings.h"
#include "Ocr.h"
#include "EngineMupdf.h"
#include "Translations.h"

static Mutex gWebDocStyleMutex;
static WebDocStyle gMarkdownStyle;
static WebDocStyle gHtmlStyle;

static void UpdateWebDocStyle(WebDocStyle& current, WebDocStyle style) {
    Str name = EbookFontNameFromSetting(style.fontName);
    style.fontName = str::Eq(name, current.fontName) ? current.fontName : str::Dup(GetPermArena(), name);
    style.fontSize = style.fontSize > 0 && style.fontSize < 256 ? style.fontSize : 0;
    style.lineSpacing = style.lineSpacing >= 0.5f && style.lineSpacing <= 5.f ? style.lineSpacing : 0;
    current = style;
}

void SetWebDocStyles(WebDocStyle markdown, WebDocStyle html) {
    ScopedMutex lock(&gWebDocStyleMutex);
    UpdateWebDocStyle(gMarkdownStyle, markdown);
    UpdateWebDocStyle(gHtmlStyle, html);
}

WebDocStyle GetWebDocStyle(FileType kind) {
    ScopedMutex lock(&gWebDocStyleMutex);
    return kind == FileType::Markdown ? gMarkdownStyle : gHtmlStyle;
}

TempStr WebDocMetricsCssTemp(const WebDocStyle& style, float fontSizePt) {
    TempStr css;
    if (fontSizePt > 0) {
        css = fmt("html, body { font-size: %gpt !important; }\n", fontSizePt);
    }
    if (style.lineSpacing > 0) {
        TempStr spacing =
            fmt("body, p, li, dt, dd, td, th, blockquote { line-height: %g !important; }\n", style.lineSpacing);
        css = css ? str::JoinTemp(css, spacing) : spacing;
    }
    return css;
}

// A5
static float layoutA5DxPt = 420.F;
static float layoutA5DyPt = 595.F;

static float layoutFontEm = 11.F;

// Shape of the window a reflowable ebook should be laid out for, as
// height / width. A reflow document is laid out once, into a page of a fixed
// size, and Fit Width then only scales that page -- so with the A5 default a
// width-fitted page is ~1.4x taller than any landscape window and has to be
// scrolled through before turning it (issue #3472). Deriving the layout height
// from the window's shape makes one page one screen. 0 keeps the fixed page.
static thread_local float gEbookLayoutAspect = 0.F;
// layout height for ebooks loaded after this call, as a fraction of the layout
// width; 0 restores the fixed A5 page. EBookUI.LayoutDy overrides it
float EngineMupdfSetEbookLayoutAspect(float dyOverDx) {
    if (dyOverDx < 0.05f || dyOverDx > 20.f) {
        dyOverDx = 0.f;
    }
    float prev = gEbookLayoutAspect;
    gEbookLayoutAspect = dyOverDx;
    return prev;
}

// in mupdf_load_system_font.c
#if OS_WIN
extern "C" void install_load_windows_font_funcs(fz_context* ctx);
#elif OS_LINUX
extern "C" void install_load_linux_font_funcs(fz_context* ctx);
#elif OS_DARWIN
extern "C" void install_load_mac_font_funcs(fz_context* ctx);
#endif

static AnnotationType AnnotationTypeFromPdfAnnot(enum pdf_annot_type tp) {
    return (AnnotationType)tp;
}

Kind kindEngineMupdf = "enginePdf";

// Whether to enable mupdf's JavaScript engine for newly loaded PDFs (form-field
// calculate/validate/format). Set by the app from the DisableJavaScript pref;
// PdfPreview/PdfFilter don't link Settings, so they keep the default.
static AtomicBool gDisableFormJavaScript = false;
// disable mupdf's JavaScript engine for PDFs loaded after this call
void EngineMupdfSetDisableJavaScript(bool disable) {
    AtomicBoolSet(&gDisableFormJavaScript, disable);
}

// set once at startup, before any document loads
static PdfScriptEventHandler gPdfScriptEventHandler = nullptr;

void EngineMupdfSetScriptEventHandler(PdfScriptEventHandler fn) {
    gPdfScriptEventHandler = fn;
}

// Appends "name=value" with value percent-encoded: a raw '&', '?', '#' or
// CR/LF from the document would add parameters or mail headers (a silent Bcc)
static void AppendMailtoField(str::Builder& b, Str name, Str value) {
    if (len(value) == 0) {
        return;
    }
    b.AppendChar(str::Contains(b, StrL("?")) ? '&' : '?');
    b.Append(name);
    b.AppendChar('=');
    b.Append(url::EncodeMayTruncateTemp(value, 4096));
}

// doc.mailDoc() as a mailto: url. The recipient is the url's path, with '@'
// kept readable and every other reserved character encoded.
TempStr PdfMailtoUrlTemp(Str to, Str cc, Str bcc, Str subject, Str body) {
    str::Builder b;
    b.Append(StrL("mailto:"));
    if (len(to) > 0) {
        TempStr enc = url::EncodeMayTruncateTemp(to, 1024);
        enc = str::ReplaceTemp(enc, StrL("%40"), StrL("@"));
        enc = str::ReplaceTemp(enc, StrL("%2C"), StrL(","));
        b.Append(enc);
    }
    AppendMailtoField(b, StrL("cc"), cc);
    AppendMailtoField(b, StrL("bcc"), bcc);
    AppendMailtoField(b, StrL("subject"), subject);
    AppendMailtoField(b, StrL("body"), body);
    return ToStrTemp(b);
}

static void PdfDocEventCallback(fz_context* ctx, pdf_document*, pdf_doc_event* evt, void* data) {
    PdfScriptEventHandler fn = gPdfScriptEventHandler;
    if (!fn || !evt) {
        return;
    }
    PdfScriptEvent ev;
    ev.engine = (EngineBase*)data;
    switch (evt->type) {
        case PDF_DOCUMENT_EVENT_ALERT: {
            // mupdf pre-seeds button_pressed with what Acrobat answers when the
            // box is dismissed; we answer asynchronously, so that stands
            pdf_alert_event* a = pdf_access_alert_event(ctx, evt);
            ev.kind = PdfScriptEventKind::Alert;
            ev.title = Str(a->title);
            ev.message = Str(a->message);
            break;
        }
        case PDF_DOCUMENT_EVENT_PRINT:
            ev.kind = PdfScriptEventKind::Print;
            break;
        case PDF_DOCUMENT_EVENT_LAUNCH_URL:
            ev.kind = PdfScriptEventKind::LaunchUrl;
            ev.url = Str(pdf_access_launch_url_event(ctx, evt)->url);
            break;
        case PDF_DOCUMENT_EVENT_MAIL_DOC: {
            pdf_mail_doc_event* m = pdf_access_mail_doc_event(ctx, evt);
            ev.kind = PdfScriptEventKind::MailDoc;
            ev.url = PdfMailtoUrlTemp(Str(m->to), Str(m->cc), Str(m->bcc), Str(m->subject), Str(m->message));
            break;
        }
        case PDF_DOCUMENT_EVENT_EXEC_MENU_ITEM:
            ev.kind = PdfScriptEventKind::MenuItem;
            ev.message = Str(pdf_access_exec_menu_item_event(ctx, evt));
            break;
        default:
            // PDF_DOCUMENT_EVENT_SUBMIT is never issued by mupdf
            return;
    }
    fn(ev);
}

// Whether a PDF may load an image from an external sibling file (issue #3731).
// Set by the app from the AllowExternalImages pref; off by default (and in the
// PdfPreview/PdfFilter DLLs, which don't link Settings).
static AtomicBool gAllowExternalImages = false;
// allow PDFs to load images from an external sibling file (#3731), for PDFs
// loaded after this call; set from gSettings->allowExternalImages
void EngineMupdfSetAllowExternalImages(bool allow) {
    AtomicBoolSet(&gAllowExternalImages, allow);
}

// Build a TOC from numbered headings when a document has no outline.
static AtomicBool gAutoHeadingToc = false;
void EngineMupdfSetAutoHeadingToc(bool enable) {
    AtomicBoolSet(&gAutoHeadingToc, enable);
}

static AtomicBool gShowAnnotAuthorInTooltip = false;
void EngineMupdfSetAnnotAuthorInTooltip(AnnotAuthorVisibility visibility) {
    AtomicBoolSet(&gShowAnnotAuthorInTooltip, visibility == AnnotAuthorVisibility::Show);
}

EngineMupdf* AsEngineMupdf(EngineBase* engine) {
    if (!engine || !IsOfKind(engine, kindEngineMupdf)) {
        return nullptr;
    }
    return (EngineMupdf*)engine;
}

bool EngineMupdfHeadingTocPending(EngineBase* engine) {
    EngineMupdf* e = AsEngineMupdf(engine);
    return e && e->HeadingTocPending();
}

void EngineMupdfStartHeadingToc(EngineBase* engine, const Func0& onDone, HeadingTocStart start) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e) {
        return;
    }
    if (start == HeadingTocStart::IfEnabled && !AtomicBoolGet(&gAutoHeadingToc)) {
        return;
    }
    e->headingTocDoneCb = onDone;
    e->StartHeadingTocIfNeeded();
}

void EngineMupdfCancelHeadingToc(EngineBase* engine) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e) {
        return;
    }
    AtomicIntSet(&e->headingTocCancel, 1);
    e->headingTocDoneCb = {};
}

void EngineMupdfCancelLoadAllAnnotations(EngineBase* engine) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e) {
        return;
    }
    // the load thread reads annotLoadDoneCb: leave it alone, the flag is enough
    AtomicIntSet(&e->annotLoadCancel, 1);
}

// lets the UI ask without pulling in mupdf headers (declared in EngineAll.h)
Str EngineEbookFontUnavailable(EngineBase* engine) {
    EngineMupdf* e = AsEngineMupdf(engine);
    return e ? e->ebookFontUnavailable : Str{};
}

class FitzAbortCookie : public AbortCookie {
  public:
    fz_cookie cookie;
    FitzAbortCookie() {
        memset(&cookie, 0, sizeof(cookie));
        // Unknown progress avoids MuPDF pre-counting annotations; the cookie is only used for aborting.
        cookie.progress_max = (size_t)-1;
    }
    void Abort() override { cookie.abort = 1; }
    void* GetData() override { return (void*)&cookie; }
};

// copy of fz_is_external_link without ctx
static bool IsExternalLink(Str uri) {
    if (len(uri) == 0) {
        return false;
    }
    int i = 0;
    while (i < uri.len && uri.s[i] >= 'a' && uri.s[i] <= 'z') {
        ++i;
    }
    return i < uri.len && uri.s[i] == ':';
}

static Str FzGetURL(fz_link* link, fz_outline* outline) {
    if (link) {
        return Str(link->uri);
    }
    if (outline) {
        return Str(outline->uri);
    }
    return {};
}

struct PageDestinationMupdf : IPageDestination {
    fz_outline* outline = nullptr;
    fz_link* link = nullptr;

    Str value;
    Str name;

    // destination on the target page, resolved from the link URI.
    // Valid after hasResolvedCoords; x/y/w/h may be kDestUseDefault when the
    // PDF destination left a coordinate unspecified (null / Fit).
    // IPageDestination::rect stays the source annotation box (issue #5944).
    float destX = 0.f;
    float destY = 0.f;
    float destW = kDestUseDefault;
    float destH = kDestUseDefault;
    bool hasResolvedCoords = false;
    // /XYZ zoom level requested by the link (1.0 = 100%). 0 means
    // "not specified" — caller should use document default.
    float destZoom = 0.f;
    // a box to mark after the jump, from the link's own script (EPLAN's
    // highlight(), see ApplyEplanHighlights); 0 if none
    int markPageNo = 0;
    RectF markRect;

    PageDestinationMupdf(fz_link* l, fz_outline* o) {
        // exactly one must be provided
        kind = kindDestinationMupdf;
        link = l;
        outline = o;
    }

    RectF GetRect() override {
        // Prefer URI-resolved coords (page-level /Fit and /XYZ nulls become
        // kDestUseDefault). outline->x/y are often 0 and would scroll to the
        // bottom of the page in PDF space. FitR keeps width/height on destW/H;
        // `rect` is the source annotation and must not be used as the dest
        // (issue #5944).
        if (hasResolvedCoords) {
            return RectF{destX, destY, destW, destH};
        }
        if (outline) {
            RectF r{outline->x, outline->y, 0, 0};
            return r;
        }
        return rect;
    }

    RectF GetDestPoint() override {
        if (hasResolvedCoords) {
            return RectF{destX, destY, 0, 0};
        }
        if (outline) {
            return RectF{outline->x, outline->y, 0, 0};
        }
        return {};
    }

    float GetZoom() override { return destZoom; }

    ~PageDestinationMupdf() override {
        str::Free(value);
        str::Free(name);
    }

    Str GetValue() override;
    Str GetName() override;
};

Str PageDestinationMupdf::GetValue() {
    if (value) {
        return value;
    }

    Str uri = FzGetURL(link, outline);
    if (uri && IsExternalLink(uri)) {
        value = str::Dup(url::DecodeTemp(uri));
    }
    return value;
}

Str PageDestinationMupdf::GetName() {
    if (name) {
        return name;
    }
    if (outline && outline->title) {
        name = str::Dup(Str(outline->title));
    }
    return name;
}

static NO_INLINE RectF FzGetRectF(fz_link* link) {
    if (link) {
        return ToRectF(link->rect);
    }
    return {};
}

// Map a MuPDF/Adobe link destination to Sumatra rect + zoom for ScrollTo.
// zoomOut: 0 = leave zoom; >0 absolute fraction (1 = 100%); negative =
// virtual modes (kZoomFitPage / FitWidth / FitContent). (issue #5828)
static void DestFromFzLinkDest(const fz_link_dest& ldest, RectF* rectOut, float* zoomOut) {
    float x = isnan(ldest.x) ? kDestUseDefault : ldest.x;
    float y = isnan(ldest.y) ? kDestUseDefault : ldest.y;
    float w = isnan(ldest.w) ? kDestUseDefault : ldest.w;
    float h = isnan(ldest.h) ? kDestUseDefault : ldest.h;
    float zoom = 0.f;

    switch (ldest.type) {
        case FZ_LINK_DEST_XYZ:
            w = h = kDestUseDefault;
            // mupdf reports zoom as percentage (100 = 100%); we use 1.0 as 100%.
            if (!isnan(ldest.zoom) && ldest.zoom > 0) {
                zoom = ldest.zoom / 100.f;
            }
            break;
        case FZ_LINK_DEST_FIT:
            zoom = kZoomFitPage;
            x = y = w = h = kDestUseDefault;
            break;
        case FZ_LINK_DEST_FIT_H:
            // Fit page width; optional top (y)
            zoom = kZoomFitWidth;
            x = w = h = kDestUseDefault;
            break;
        case FZ_LINK_DEST_FIT_V:
            // Fit page height (no dedicated mode → Fit Page); optional left (x)
            zoom = kZoomFitPage;
            y = w = h = kDestUseDefault;
            break;
        case FZ_LINK_DEST_FIT_B:
            zoom = kZoomFitContent;
            x = y = w = h = kDestUseDefault;
            break;
        case FZ_LINK_DEST_FIT_BH:
            // Fit content width; optional top (y)
            zoom = kZoomFitVisible;
            x = w = h = kDestUseDefault;
            break;
        case FZ_LINK_DEST_FIT_BV:
            // Fit content height; optional left (x)
            zoom = kZoomFitContent;
            y = w = h = kDestUseDefault;
            break;
        case FZ_LINK_DEST_FIT_R:
            // rectangle in x,y,w,h — scroll/zoom handled by ScrollTo FitR path
            break;
        default:
            w = h = kDestUseDefault;
            break;
    }
    if (rectOut) {
        *rectOut = RectF{x, y, w, h};
    }
    if (zoomOut) {
        *zoomOut = zoom;
    }
}

// pageNo is 0-based (-1 if unresolved); returns it 1-based, and the coordinates
static int LinkDestPageNo(const fz_link_dest& ldest, int pageNo, float* xp, float* yp, float* zoomp, RectF* rectp) {
    if (pageNo < 0) {
        return -1;
    }
    // Match HandleLinkMupdf: unspecified PDF coords are NaN and must stay
    // kDestUseDefault so ScrollTo lands on the page top, not user-space (0,0)
    // (bottom of the page in PDF coords) which can make continuous view report
    // the next page as current (#2799 / page-level outline destinations).
    RectF rect;
    float zoom = 0.f;
    DestFromFzLinkDest(ldest, &rect, &zoom);
    if (xp) {
        *xp = rect.x;
    }
    if (yp) {
        *yp = rect.y;
    }
    if (zoomp) {
        *zoomp = zoom;
    }
    if (rectp) {
        *rectp = rect;
    }
    return pageNo + 1;
}

static int ResolveLink(fz_context* ctx, fz_document* doc, Str uri, float* xp, float* yp, float* zoomp = nullptr,
                       RectF* rectp = nullptr) {
    if (len(uri) == 0) {
        return -1;
    }
    int pageNo = -1;
    fz_link_dest ldest{};

    fz_var(ldest);
    fz_var(pageNo);
    fz_try(ctx) {
        ldest = fz_resolve_link_dest(ctx, doc, CStrTemp(uri));
        pageNo = fz_page_number_from_location(ctx, doc, ldest.loc);
    }
    fz_catch(ctx) {
        fz_warn(ctx, "fz_resolve_link_dest failed");
        fz_report_error(ctx);
        pageNo = -1;
    }
    return LinkDestPageNo(ldest, pageNo, xp, yp, zoomp, rectp);
}

// For mupdf's html-doc (HTML, FB2, MOBI, Markdown, text; e->isHtmlDoc),
// fz_load_outline() resolved the entries at layout, all in one walk
// (ext/patches/0094). ResolveLink() gets the same destination, but walks the
// whole document for each entry.
static int ResolveHtmlOutlineEntry(fz_context* ctx, fz_document* doc, fz_outline* outline, float* xp, float* yp,
                                   float* zoomp, RectF* rectp) {
    if (outline->page.page < 0) {
        return -1;
    }
    int pageNo = -1;
    fz_var(pageNo);
    fz_try(ctx) {
        pageNo = fz_page_number_from_location(ctx, doc, outline->page);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        pageNo = -1;
    }
    // what htdoc_resolve_link() makes (fz_make_link_dest_xyz, not exported from libsumatrapdf)
    fz_link_dest ldest = {outline->page, FZ_LINK_DEST_XYZ, outline->x, outline->y, NAN, NAN, 0};
    return LinkDestPageNo(ldest, pageNo, xp, yp, zoomp, rectp);
}

// resolves just the chapter a uri targets, without laying it out. epub only
// lays out a chapter to find a #fragment inside it, so strip the fragment first
static int ResolveLinkChapterOnly(fz_context* ctx, fz_document* doc, Str uri) {
    if (len(uri) == 0) {
        return -1;
    }
    Str path = uri;
    Str fragment = str::SliceFromChar(path, '#');
    if (fragment) {
        path = Str(path.s, (int)(fragment.s - path.s));
    }
    fz_link_dest ldest{};
    fz_var(ldest);
    fz_try(ctx) {
        ldest = fz_resolve_link_dest(ctx, doc, CStrTemp(path));
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return -1;
    }
    if (ldest.loc.chapter < 0) {
        return -1;
    }
    return ldest.loc.chapter + 1;
}

// MuPDF html/md link URIs for relative hrefs are built with an empty base file,
// so e.g. [other](other.md) becomes "/other.md". Treat those like the HTML
// ebook engine: launch a local file Sumatra can open.
static bool IsMupdfLocalFileLink(Str uri, TempStr* pathOut, Str* fragmentOut) {
    if (len(uri) == 0 || uri.s[0] == '#') {
        return false;
    }
    if (str::StartsWith(uri, StrL("file:")) || IsExternalUrl(uri) || IsExternalLink(uri)) {
        return false;
    }

    TempStr path = str::DupTemp(uri);
    Str pathStr = path;
    Str fragment = str::SliceFromChar(pathStr, '#');
    if (fragment) {
        pathStr = Str(pathStr.s, (int)(fragment.s - pathStr.s));
        fragment = Str(fragment.s + 1);
    }
    // MuPDF uses unix paths; strip a leading slash from relative URIs.
    str::TrimAny(pathStr, "/\\");
    if (len(pathStr) == 0) {
        return false;
    }
#if OS_WIN
    path = str::ReplaceTemp(pathStr, StrL("/"), StrL("\\"));
#else
    // ng: '/' is the separator here; a '\\' path is not found
    path = str::DupTemp(pathStr);
#endif

    FileType kind = GuessFileTypeFromName(path);
    if (!IsEngineMupdfSupportedFileType(kind)) {
        return false;
    }
    *pathOut = path;
    *fragmentOut = fragment;
    return true;
}

// a link from an EPUB page to a file in the EPUB that isn't a chapter, e.g. the
// media of a <video> (#6421). The app extracts the file and opens it
static bool IsEpubEmbeddedFileLink(EngineMupdf* e, Str uri) {
    if (len(uri) == 0 || str::Contains(uri, StrL("#")) || IsExternalLink(uri)) {
        return false;
    }
    if (!EngineMupdfIsEpub(e)) {
        return false;
    }
    // a chapter link that didn't resolve isn't a file to open
    Str ext = path::GetExtTemp(uri);
    return !str::EqI(ext, StrL(".html")) && !str::EqI(ext, StrL(".xhtml")) && !str::EqI(ext, StrL(".htm"));
}

template <typename T, typename... Args>
static T* AllocDest(Arena* a, Args&&... args) {
    if (a) {
        return New<T>(a, std::forward<Args>(args)...);
    }
    return new T(std::forward<Args>(args)...);
}

static IPageDestination* NewPageDestinationMupdf(EngineMupdf* e, fz_link* link, fz_outline* outline,
                                                 Arena* destArena = nullptr) {
    ReportIf(link && outline);
    ReportIf(!link && !outline);
    fz_context* ctx = e->Ctx();
    fz_document* doc = e->_doc;
    Str uri = FzGetURL(link, outline);
    Str maybePath = uri;

    if (str::TrimPrefix(maybePath, StrL("file:"))) {
        // decode: file:path%20to_file.pdf#page=1

        // this is to handle file:// and
        // file:/// (which I assume is a mistake in PDF)
        str::TrimPrefix(maybePath, StrL("/"));
        str::TrimPrefix(maybePath, StrL("/"));
        str::TrimPrefix(maybePath, StrL("/"));

        TempStr path = str::DupTemp(maybePath);
        Str pathStr = path;
        Str destStr = str::SliceFromChar(pathStr, '#');
        if (destStr) {
            pathStr = Str(pathStr.s, (int)(destStr.s - pathStr.s));
            destStr = Str(destStr.s + 1);
        }
        // mupdf url-encodes paths so we un-decode them
        TempStr pathNul = str::DupTemp(pathStr);
        fz_urldecode(pathNul.s);
        fz_cleanname(pathNul.s);

        // decoding shortened the strings: take their lengths again
        path = path::ToOSTemp(Str(pathNul.s));
        if (destStr) {
            TempStr destNul = str::DupTemp(destStr);
            fz_urldecode(destNul.s);
            destStr = Str(destNul.s);
        }

        logf("NewPageDestinationMupdf: path='%s', dest='%s'\n", path, destStr);
        if (len(path) == 0) {
            // degenerate bare "file:" uri (seen in broken PDFs)
            return nullptr;
        }
        auto* res = AllocDest<PageDestinationFile>(destArena, path, destStr);
        res->rect = FzGetRectF(link);
        return res;
    }

    if (IsExternalUrl(uri)) {
        auto* res = AllocDest<PageDestinationURL>(destArena, uri);
        res->rect = FzGetRectF(link);
        return res;
    }

    // Try to resolve the URI as an internal document location first. EPUB
    // chapter links (e.g. "OEBPS/ch1.htm") point inside the same document and
    // must navigate internally, not launch an external file. Only when the URI
    // doesn't resolve internally do we treat a relative href to a supported file
    // as a sibling file to launch (e.g. markdown "[other](other.md)").
    //
    // A chaptered doc only resolves the chapter here (cheap: no layout unless
    // the uri has a #fragment); the page and on-page coords are resolved lazily
    // by EngineMupdf::ResolveDest() when the destination is actually navigated to.
    bool resolvedInternal = false;
    int pageNo = -1;
    Location loc{};
    RectF destRect{};
    float x = 0, y = 0, z = 0;
    bool hasResolvedCoords = false;

    if (e->HasChapters()) {
        int chapter = ResolveLinkChapterOnly(ctx, doc, uri);
        if (chapter >= 1) {
            resolvedInternal = true;
            loc = {chapter, 0};
        }
    } else {
        if (outline && e->isHtmlDoc) {
            pageNo = ResolveHtmlOutlineEntry(ctx, doc, outline, &x, &y, &z, &destRect);
        } else {
            pageNo = ResolveLink(ctx, doc, uri, &x, &y, &z, &destRect);
        }
        if (pageNo > 0) {
            resolvedInternal = true;
            loc = LocFromPageNo(pageNo);
            hasResolvedCoords = true;
        }
    }

    if (!resolvedInternal) {
        TempStr localPath;
        Str localFragment;
        if (IsMupdfLocalFileLink(uri, &localPath, &localFragment)) {
            auto* res = AllocDest<PageDestinationFile>(destArena, localPath, localFragment);
            res->rect = FzGetRectF(link);
            return res;
        }
        if (IsEpubEmbeddedFileLink(e, uri)) {
            auto* res = AllocDest<PageDestination>(destArena);
            res->kind = kindDestinationLaunchEmbedded;
            res->value = str::Dup(uri);
            res->rect = FzGetRectF(link);
            return res;
        }
    }

    auto* dest = AllocDest<PageDestinationMupdf>(destArena, link, outline);
    dest->rect = FzGetRectF(link);
    dest->pageNo = pageNo;
    dest->loc = loc;
    if (hasResolvedCoords) {
        dest->destX = destRect.x;
        dest->destY = destRect.y;
        dest->destW = destRect.dx;
        dest->destH = destRect.dy;
        dest->destZoom = z;
        dest->hasResolvedCoords = true;
    }
    return dest;
}

// mupdf's fz_link doesn't hand out the annotation object it came from, so find
// it in the page's /Annots by rect (issue #1724). Can throw.
static pdf_obj* FindLinkAnnot(fz_context* ctx, pdf_document* pdfdoc, int pageNo, fz_rect linkRect, fz_matrix ctm) {
    pdf_obj* pageObj = pdf_lookup_page_obj(ctx, pdfdoc, pageNo - 1);
    pdf_obj* annots = pdf_dict_get(ctx, pageObj, PDF_NAME(Annots));
    int n = pdf_array_len(ctx, annots);
    for (int i = 0; i < n; i++) {
        pdf_obj* annot = pdf_array_get(ctx, annots, i);
        pdf_obj* subtype = pdf_dict_get(ctx, annot, PDF_NAME(Subtype));
        if (!pdf_name_eq(ctx, subtype, PDF_NAME(Link))) {
            continue;
        }
        // /Rect is in page space, fz_link::rect has the page's transform
        // applied, so compare in the same space
        fz_rect r = pdf_dict_get_rect(ctx, annot, PDF_NAME(Rect));
        r = fz_transform_rect(r, ctm);
        constexpr float kMaxDiff = 1.f;
        bool same = fabsf(r.x0 - linkRect.x0) < kMaxDiff && fabsf(r.y0 - linkRect.y0) < kMaxDiff &&
                    fabsf(r.x1 - linkRect.x1) < kMaxDiff && fabsf(r.y1 - linkRect.y1) < kMaxDiff;
        if (same) {
            return annot;
        }
    }
    return nullptr;
}

// MuPDF resolves named links to page coordinates, so inspect the annotation
// before deciding whether a page-one link is a broken hyperref footnote.
static bool IsPdfFootnoteLink(fz_context* ctx, pdf_document* doc, pdf_page* page, int pageNo, fz_rect rect) {
    if (!doc || !page) {
        return false;
    }
    bool footnote = false;
    fz_var(footnote);
    fz_try(ctx) {
        fz_rect mediabox;
        fz_matrix ctm;
        pdf_page_transform(ctx, page, &mediabox, &ctm);
        pdf_obj* annot = FindLinkAnnot(ctx, doc, pageNo, rect, ctm);
        pdf_obj* dest = pdf_dict_get(ctx, annot, PDF_NAME(Dest));
        if (!dest) {
            pdf_obj* action = pdf_dict_get(ctx, annot, PDF_NAME(A));
            if (pdf_name_eq(ctx, pdf_dict_get(ctx, action, PDF_NAME(S)), PDF_NAME(GoTo))) {
                dest = pdf_dict_get(ctx, action, PDF_NAME(D));
            }
        }
        if (pdf_is_name(ctx, dest)) {
            footnote = str::StartsWith(Str(pdf_to_name(ctx, dest)), StrL("Hfootnote."));
        } else if (pdf_is_string(ctx, dest)) {
            footnote = str::StartsWith(Str(pdf_to_text_string(ctx, dest)), StrL("Hfootnote."));
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return footnote;
}

// A link annotation can carry a human-readable description of where it goes in
// its /Contents, which is what a viewer has to show for a link that has no URL
// to show instead.
static Str PdfLinkContents(fz_context* ctx, pdf_document* pdfdoc, pdf_page* pdfpage, int pageNo, fz_rect linkRect) {
    if (!pdfdoc || !pdfpage) {
        return {};
    }
    Str res;
    fz_try(ctx) {
        fz_rect mediabox;
        fz_matrix ctm;
        pdf_page_transform(ctx, pdfpage, &mediabox, &ctm);
        pdf_obj* annot = FindLinkAnnot(ctx, pdfdoc, pageNo, linkRect, ctm);
        const char* s = annot ? pdf_dict_get_text_string(ctx, annot, PDF_NAME(Contents)) : nullptr;
        if (s && *s) {
            res = str::Dup(Str(s));
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return res;
}

// A link's /QuadPoints are its clickable areas within /Rect: a link broken over
// two lines is one annotation with a quad per line (PDF/UA-2), or a link isn't
// rectangular at all (issue #6472). Malformed ones are ignored: /Rect it is.
static void PdfLinkQuads(fz_context* ctx, pdf_document* pdfdoc, pdf_page* pdfpage, int pageNo, fz_rect linkRect,
                         Vec<QuadF>& quadsOut) {
    if (!pdfdoc || !pdfpage) {
        return;
    }
    fz_try(ctx) {
        fz_rect mediabox;
        fz_matrix ctm;
        pdf_page_transform(ctx, pdfpage, &mediabox, &ctm);
        pdf_obj* annot = FindLinkAnnot(ctx, pdfdoc, pageNo, linkRect, ctm);
        pdf_obj* qp = annot ? pdf_dict_get(ctx, annot, PDF_NAME(QuadPoints)) : nullptr;
        int n = pdf_array_len(ctx, qp);
        if (n > 0 && n % 8 == 0) {
            auto pt = [&](int i) {
                fz_point p = {pdf_array_get_real(ctx, qp, i), pdf_array_get_real(ctx, qp, i + 1)};
                p = fz_transform_point(p, ctm);
                return PointF(p.x, p.y);
            };
            for (int i = 0; i < n; i += 8) {
                VecAppend(quadsOut, QuadF{pt(i), pt(i + 2), pt(i + 4), pt(i + 6)});
            }
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        VecReset(quadsOut);
    }
}

static bool PointInPolygon(PointF pt, const PointF* poly, int n) {
    bool inside = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        const PointF& a = poly[i];
        const PointF& b = poly[j];
        if ((a.y > pt.y) != (b.y > pt.y) && pt.x < ((b.x - a.x) * (pt.y - a.y) / (b.y - a.y)) + a.x) {
            inside = !inside;
        }
    }
    return inside;
}

// Writers list a quad's corners in Acrobat's order (UL, UR, LL, LR) or, as the
// spec says, around it: either way counts
static bool PointInLinkQuad(PointF pt, const QuadF& q) {
    PointF acrobatOrder[4] = {q.ul, q.ur, q.lr, q.ll};
    PointF polygonOrder[4] = {q.ul, q.ur, q.ll, q.lr};
    return PointInPolygon(pt, acrobatOrder, 4) || PointInPolygon(pt, polygonOrder, 4);
}

static bool LinkContainsPoint(IPageElement* el, PointF pt) {
    if (!el->GetRect().Contains(pt)) {
        return false;
    }
    if (!el->Is(kindPageElementDest)) {
        return true;
    }
    auto* link = (PageElementDestination*)el;
    if (len(link->quads) == 0) {
        return true;
    }
    for (const QuadF& q : link->quads) {
        if (PointInLinkQuad(pt, q)) {
            return true;
        }
    }
    return false;
}

static PageElementDestination* NewLinkDestination(int srcPageNo, EngineMupdf* e, fz_link* link, fz_outline* outline) {
    auto* dest = NewPageDestinationMupdf(e, link, outline);
    if (!dest) {
        return nullptr;
    }
    auto* res = new PageElementDestination(dest);
    res->pageNo = srcPageNo;
    res->rect = dest->rect;
    return res;
}

struct LinkRectList {
    StrVec links;
    Vec<fz_rect> coords;
};

fz_rect ToFzRect(RectF rect) {
    return {rect.x, rect.y, rect.x + rect.dx, rect.y + rect.dy};
}

RectF ToRectF(fz_rect rect) {
    return RectF::FromXY(rect.x0, rect.y0, rect.x1, rect.y1);
}

static bool IsPointInRect(fz_rect rect, fz_point pt) {
    return ToRectF(rect).Contains(PointF(pt.x, pt.y));
}

static fz_matrix FzCreateViewCtm(fz_rect mediabox, float zoom, int rotation) {
    fz_matrix ctm = fz_pre_scale(fz_rotate((float)rotation), zoom, zoom);

    rotation = (rotation + 360) % 360;
    if (90 == rotation) {
        ctm = fz_pre_translate(ctm, 0, -mediabox.y1);
    } else if (180 == rotation) {
        ctm = fz_pre_translate(ctm, -mediabox.x1, -mediabox.y1);
    } else if (270 == rotation) {
        ctm = fz_pre_translate(ctm, -mediabox.x1, 0);
    }

    ReportIf(fz_matrix_expansion(ctm) <= 0);
    if (fz_matrix_expansion(ctm) == 0) {
        return fz_identity;
    }

    return ctm;
}

// TODO: maybe make dpi a float as well
static float DpiScale(float x, int dpi) {
    ReportIf(dpi < 70.F);
    // TODO: maybe implement step scaling like mupdf
    float res = x * (float)dpi;
    res = res / 96.F;
    return res;
}

static float FzRectOverlap(fz_rect r1, fz_rect r2) {
    if (fz_is_empty_rect(r1)) {
        return 0.0F;
    }
    fz_rect isect = fz_intersect_rect(r1, r2);
    return (isect.x1 - isect.x0) * (isect.y1 - isect.y0) / ((r1.x1 - r1.x0) * (r1.y1 - r1.y0));
}

static float FzRectOverlap(fz_rect r1, RectF r2f) {
    if (fz_is_empty_rect(r1)) {
        return 0.0F;
    }
    fz_rect r2 = ToFzRect(r2f);
    fz_rect isect = fz_intersect_rect(r1, r2);
    return (isect.x1 - isect.x0) * (isect.y1 - isect.y0) / ((r1.x1 - r1.x0) * (r1.y1 - r1.y0));
}

static TempWStr PdfToWStrTemp(fz_context* ctx, pdf_obj* obj) {
    char* s = pdf_new_utf8_from_pdf_string_obj(ctx, obj);
    TempWStr res = ToWStrTemp(Str(s));
    fz_free(ctx, s);
    return res;
}

static TempStr PdfToUtf8Temp(fz_context* ctx, pdf_obj* obj) {
    char* s = pdf_new_utf8_from_pdf_string_obj(ctx, obj);
    TempStr res = str::DupTemp(Str(s));
    fz_free(ctx, s);
    return res;
}

// some PDF documents contain control characters in outline titles or /Info properties
// we replace them with spaces and cleanup for display with NormalizeWSInPlace()
static void PdfCleanStringInPlace(WStr& ws) {
    if (len(ws) == 0) {
        return;
    }
    for (int i = 0; i < ws.len; i++) {
        WCHAR c = ws.s[i];
        if (c < 0x20) {
            ws.s[i] = ' ';
        } else if (c == 0xfffd) {
            // https://github.com/sumatrapdfreader/sumatrapdf/issues/4965
            // TODO: was there mupdf change that caused this?
            ws.s[i] = 0;
            ws.len = i;
            break;
        }
    }
    ws.len -= wstr::NormalizeWSInPlace(ws);
}

static void* FzMemdup(fz_context* ctx, void* p, size_t size) {
    void* res = fz_malloc_no_throw(ctx, size);
    if (!res) {
        return nullptr;
    }
    memcpy(res, p, size);
    return res;
}

// a copy of data in a buffer owned by mupdf, nullptr on failure
static fz_buffer* FzBufferFromData(fz_context* ctx, const u8* data, int size) {
    // TODO: we copy so that the memory ends up in chunk allocated
    // by libsumatrapdf so that it works across dll boundaries.
    // We can either use  fz_new_buffer_from_shared_data
    // and free the data on the side or create Allocator that
    // uses fz_malloc_no_throw and pass it to ReadFileWithArena
    void* dataCopy = FzMemdup(ctx, (void*)data, size);
    if (!dataCopy) {
        return nullptr;
    }
    fz_buffer* buf = nullptr;
    fz_var(buf);
    fz_try(ctx) {
        buf = fz_new_buffer_from_data(ctx, (u8*)dataCopy, size);
    }
    fz_catch(ctx) {
        fz_free(ctx, dataCopy);
        fz_report_error(ctx);
    }
    return buf;
}

// bytesOut, if given, gets a reference to the buffer the stream reads from
static fz_stream* FzStreamFromData(fz_context* ctx, const u8* data, int size, fz_buffer** bytesOut = nullptr) {
    fz_stream* stm = nullptr;
    fz_buffer* buf = FzBufferFromData(ctx, data, size);
    if (!buf) {
        return nullptr;
    }
    fz_var(buf);
    fz_try(ctx) {
        stm = fz_open_buffer(ctx, buf);
        if (bytesOut) {
            *bytesOut = fz_keep_buffer(ctx, buf);
        }
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        stm = nullptr;
        fz_report_error(ctx);
    }
    return stm;
}

// maximum size of a file that's entirely loaded into memory before parsed
// and displayed; larger files will be kept open while they're displayed
// so that their content can be loaded on demand in order to preserve memory
constexpr i64 kMaxMemoryFileSize = 32LL * 1024 * 1024;

static fz_stream* FzReadFileIfSmall(fz_context* ctx, Str path, fz_buffer** bytesOut) {
    fz_stream* stm = nullptr;
    i64 fileSize = file::GetSize(path);
    // load small files entirely into memory so that they can be
    // overwritten even by programs that don't open files with FILE_SHARE_READ
    bool isSmallFile = fileSize > 0 && fileSize < kMaxMemoryFileSize;
    if (!isSmallFile) {
        return nullptr;
    }

    Str d = file::ReadFile(path);
    if (len(d) == 0) {
        // failed to read
        return nullptr;
    }

    stm = FzStreamFromData(ctx, (u8*)d.s, len(d), bytesOut);
    str::Free(d);
    return stm;
}

/*
https://github.com/sumatrapdfreader/sumatrapdf/issues/4514
Some PDF files have garbage at the beginning, before the %PDF- marker
Sometimes removing this garbage fixes the file for mupdf
*/
static fz_stream* FzReadMaybeFixPDF(fz_context* ctx, Str path) {
    fz_stream* stm;
    // fast fail: read enough to check if this is PDF file with garbage
    char buf[1024];
    size_t bufSize = dimof(buf);
    int n = file::ReadN(path, (u8*)buf, bufSize);
    if (n < 1024) {
        return nullptr;
    }
    n = str::IndexOf(Str(buf, n), StrL("%PDF-"));
    if (n <= 0) {
        // not PDF or no garbage at the beginning
        return nullptr;
    }

    Str d = file::ReadFile(path);
    if (len(d) == 0) {
        // failed to read
        return nullptr;
    }

    // strip garbage
    const u8* data = (u8*)d.s + n;
    int size = len(d) - n;
    stm = FzStreamFromData(ctx, data, size);
    str::Free(d);
    return stm;
}

// bytesOut gets the whole file when it was read into memory
static fz_stream* FzOpenOrReadFile(fz_context* ctx, Str path, fz_buffer** bytesOut) {
    fz_stream* stm = nullptr;
    // OneNote/Outlook cache files: always load fully so we drop the original
    // handle even when the copy-on-open path could not run (issue #4705).
    if (path::IsEphemeralHostFile(path)) {
        Str d = file::ReadFile(path);
        if (len(d) > 0) {
            stm = FzStreamFromData(ctx, (u8*)d.s, len(d), bytesOut);
        }
        str::Free(d);
        if (stm) {
            return stm;
        }
    } else {
        stm = FzReadFileIfSmall(ctx, path, bytesOut);
        if (stm) {
            return stm;
        }
    }
#if OS_WIN
    WCHAR* pathW = CWStrTemp(path);
    fz_try(ctx) {
        stm = fz_open_file_w(ctx, pathW);
    }
#else
    char* pathZ = CStrTemp(path);
    fz_try(ctx) {
        stm = fz_open_file(ctx, pathZ);
    }
#endif
    fz_catch(ctx) {
        stm = nullptr;
        fz_report_error(ctx);
    }
    return stm;
}

static void FzStreamFingerprint(fz_context* ctx, fz_stream* stm, u8 digest[16]) {
    i64 fileLen = -1;
    fz_buffer* buf = nullptr;

    fz_try(ctx) {
        fz_seek(ctx, stm, 0, 2);
        fileLen = fz_tell(ctx, stm);
        fz_seek(ctx, stm, 0, 0);
        buf = fz_read_all(ctx, stm, fileLen);
    }
    fz_catch(ctx) {
        fz_warn(ctx, "couldn't read stream data, using a nullptr fingerprint instead");
        ZeroMemory(digest, 16);
        fz_report_error(ctx);
        return;
    }
    ReportIf(nullptr == buf);
    u8* data;
    size_t size = fz_buffer_extract(ctx, buf, &data);
    ReportIf((size_t)fileLen != size);
    fz_drop_buffer(ctx, buf);

    fz_md5 md5;
    fz_md5_init(&md5);
    fz_md5_update(&md5, data, size);
    fz_md5_final(&md5, digest);
    fz_free(ctx, data);
}

static Str FzExtractStreamData(fz_context* ctx, fz_stream* stream) {
    fz_seek(ctx, stream, 0, 2);
    i64 fileLen = fz_tell(ctx, stream);
    fz_seek(ctx, stream, 0, 0);

    fz_buffer* buf = fz_read_all(ctx, stream, fileLen);

    u8* data = nullptr;
    size_t size = fz_buffer_extract(ctx, buf, &data);
    ReportIf((size_t)fileLen != size);
    fz_drop_buffer(ctx, buf);
    if (!data || size == 0) {
        return {};
    }
    // this was allocated inside mupdf, make a copy that can be free()d
    Str res = str::Dup(Str((char*)data, (int)size));
    fz_free(ctx, data);
    return res;
}

struct SeenGlyph {
    int rune;
    RectF r;
};

static bool HasSeenGlyph(const Vec<SeenGlyph>& seen, int rune, const RectF& r) {
    // A "duplicate" glyph is one drawn on top of an earlier one (e.g. faux-bold
    // double-strike or an overprinted shadow); its box overlaps the earlier one
    // almost entirely. Two *adjacent* identical letters (e.g. the "ll" in
    // "Yellow") sit side by side and barely overlap, so they must NOT be treated
    // as duplicates. Comparing integer-rounded boxes can't tell them apart
    // once the glyph is ~1px wide (small CAD net names, issue #5968):
    // RectF::Round() expands outward, so "II" / "22" share most of a 1–2px
    // box and the second letter was dropped. Compare the float boxes instead
    // (#5766 still holds: adjacent "ll" barely overlap in float space).
    float area = r.dx * r.dy;
    if (area <= 0) {
        return false;
    }
    for (const SeenGlyph& glyph : seen) {
        if (glyph.rune != rune) {
            continue;
        }
        RectF inter = glyph.r.Intersect(r);
        if (inter.IsEmpty()) {
            continue;
        }
        float interArea = inter.dx * inter.dy;
        float seenArea = glyph.r.dx * glyph.r.dy;
        float minArea = std::min(area, seenArea);
        if (minArea > 0 && interArea * 2 > minArea) {
            return true;
        }
    }
    return false;
}

static void AddSeenGlyph(Vec<SeenGlyph>& seen, int rune, const RectF& r) {
    VecAppend(seen, {rune, r});
}

// True Unicode scalar (not surrogate, not out of range). fz_runetochar will still
// encode surrogates as 3-byte sequences, but those are illegal UTF-8; Utf8CodepointCount
// then counts each byte as its own codepoint while we only append one rect, tripping
// ReportIf in FzTextPageToUtf8 (debug report 8bdec9f53000001, PIC datasheet PDF).
static bool IsUnicodeScalar(int rune) {
    unsigned int c = (unsigned int)rune;
    if (c > 0x10FFFF) {
        return false;
    }
    // UTF-16 surrogates are not valid Unicode scalar values
    return c < 0xD800 || c > 0xDFFF;
}

// True if this space is only tracking/justification between syllables, not a
// real word break. PDFs that place space operators (or MuPDF synthetic spaces)
// between every syllable produce "Kro nik, im mün" on copy (#5627).
//
// Measure from the space's own origin to the next letter, not from the previous
// letter's font-box right edge. Without FZ_STEXT_ACCURATE_BBOXES the quad is
// font-height, so italic shear of the full ascender can push prev.quad.x1 past
// the next origin and a real ~0.25em word space looks negative (bug-5627
// "Helicobacter pylori" after matching 3.6.1 selection boxes).
static bool IsTrackingSpace(const fz_stext_char* space, const fz_stext_char* nextNonSpace) {
    if (!space || !nextNonSpace) {
        return false;
    }
    // Tracking spaces are a left-to-right problem. In right-to-left text the
    // next letter is to the left, or at the space's origin for a diacritic, so
    // every real word space would look like tracking (#6483).
    if (IsRtlCodepoint(nextNonSpace->c)) {
        return false;
    }
    float gap = nextNonSpace->origin.x - space->origin.x;
    float size = space->size;
    if (size <= 0) {
        size = nextNonSpace->size;
    }
    if (size <= 0) {
        size = 1.f;
    }
    // Measured advance/size across tracking (#5627), ordinary body text, and
    // condensed headers (#5871 CompTIA / MyriadPro-BoldCond):
    //   tracking syllables: ~0.00-0.02em (often near zero)
    //   condensed real word spaces: ~0.16em
    //   body / TJ-synthesized word spaces: ~0.20-0.30em (#5868)
    // 0.1em sits between tracking and the tightest real word spaces. A higher
    // threshold (0.2em) correctly kills #5627 tracking but also deletes spaces
    // in condensed titles ("CompTIAA+Certification…") — #5871.
    //
    // Don't treat synthetic (MuPDF-inserted) spaces as more suspicious than
    // real ones: a PDF that positions words with TJ offsets instead of space
    // glyphs -- groff/troff output, for one -- gets *every* word space
    // synthesized, at a perfectly normal 0.25-0.3em gap (#5868).
    return gap < size * 0.1f;
}

struct GlyphBox {
    Rect rect;
    QuadF quad;
};

static QuadF QuadFromFz(const fz_quad& q) {
    QuadF r;
    r.ul = PointF(q.ul.x, q.ul.y);
    r.ur = PointF(q.ur.x, q.ur.y);
    r.ll = PointF(q.ll.x, q.ll.y);
    r.lr = PointF(q.lr.x, q.lr.y);
    return r;
}

static GlyphBox BoxFromChar(fz_stext_char* c) {
    GlyphBox b;
    b.rect = ToRectF(fz_rect_from_quad(c->quad)).Round();
    b.quad = QuadFromFz(c->quad);
    return b;
}

static void AddCharUtf8(fz_stext_line* /*line*/, fz_stext_char* c, str::Builder& s, Vec<GlyphBox>& boxes,
                        Vec<SeenGlyph>& seen) {
    GlyphBox box = BoxFromChar(c);
    RectF rf = ToRectF(fz_rect_from_quad(c->quad));
    int rune = c->c;
    if (HasSeenGlyph(seen, rune, rf)) {
        return;
    }

    bool isWhitespace = rune > 0 && rune <= 0x7f && str::IsWs((char)rune);
    bool isNonPrintable = rune <= 32 || (rune <= 0xffff && wstr::IsNonCharacter((WCHAR)rune));
    // Invalid scalars (surrogates / out of range) must not go through fz_runetochar:
    // that produces illegal UTF-8 that Utf8CodepointCount splits into multiple units.
    if (!IsUnicodeScalar(rune) || (isNonPrintable && !isWhitespace)) {
        s.AppendChar('?');
        VecAppend(boxes, box);
        AddSeenGlyph(seen, rune, rf);
        return;
    }
    if (isWhitespace) {
        // collapse multiple whitespace characters into one
        char prev = len(s) == 0 ? 0 : s.LastChar();
        if (prev == ' ' || prev == '\t' || prev == '\n' || prev == '\r') {
            return;
        }
        s.AppendChar(' ');
        VecAppend(boxes, box);
        AddSeenGlyph(seen, rune, rf);
        return;
    }
    char buf[4];
    int n = fz_runetochar(buf, rune);
    // One Unicode scalar → one UTF-8 sequence → one rect (codepoint-aligned coords)
    if (n <= 0 || !s.Append(Str(buf, n))) {
        return;
    }
    VecAppend(boxes, box);
    AddSeenGlyph(seen, rune, rf);
}

static void AddLineSepUtf8(str::Builder& s, Vec<GlyphBox>& boxes, Str lineSep) {
    size_t lineSepLen = (size_t)lineSep.len;
    if (lineSepLen == 0) {
        return;
    }
    // remove trailing space
    if (len(s) > 0 && s.LastChar() == ' ') {
        s.RemoveLast();
        VecRemoveLast(boxes);
    }
    s.Append(lineSep);
    for (size_t i = 0; i < lineSepLen; i++) {
        VecAppend(boxes, GlyphBox{});
    }
}

// Prefer font size over tight glyph bboxes (FZ_STEXT_ACCURATE_BBOXES makes
// line->bbox height jump between lines with/without descenders).
static float StextLineHeight(const fz_stext_line* line) {
    if (line->first_char && line->first_char->size > 0.5f) {
        return line->first_char->size;
    }
    float h = line->bbox.y1 - line->bbox.y0;
    if (h > 0.5f) {
        return h;
    }
    return 10.f;
}

// Width of the first word of line. A CJK character is a word of its own, as
// those scripts wrap anywhere.
static float FirstWordWidth(const fz_stext_line* line) {
    constexpr int kFirstCjkRune = 0x2E80;
    bool started = false;
    float x0 = 0;
    float x1 = 0;
    for (fz_stext_char* c = line->first_char; c; c = c->next) {
        if (c->c == ' ' || c->c == '\t') {
            if (started) {
                break;
            }
            continue;
        }
        fz_rect r = fz_rect_from_quad(c->quad);
        if (!started) {
            x0 = r.x0;
            started = true;
        }
        x1 = r.x1;
        if (c->c >= kFirstCjkRune) {
            break;
        }
    }
    return started ? x1 - x0 : 0;
}

// The last non-space character of line ends a sentence, a statement or a
// bracketed / quoted part: . : ; ! ? ) ] } " ' and their CJK forms.
static bool EndsSentence(const fz_stext_line* line) {
    int last = 0;
    for (fz_stext_char* c = line->first_char; c; c = c->next) {
        if (c->c != ' ' && c->c != '\t') {
            last = c->c;
        }
    }
    static const int kEnders[] = {'.',    ':',    ';',    '!',    '?',    ')',    ']',    '}',    '"',    '\'',
                                  0x2026, 0x201D, 0x2019, 0x3002, 0xFF01, 0xFF1F, 0xFF1A, 0xFF1B, 0x300D, 0x300F};
    for (int e : kEnders) {
        if (last == e) {
            return true;
        }
    }
    return false;
}

// True when nextLine is a soft wrap of the same paragraph (reflow/ebook copy
// should join with a space, not a newline — #5793).
// FB2/HTML reflow lines typically share a ~0.25–0.35em gap; paragraph spacing
// is larger (~0.5em+).
static bool IsSoftLineBreak(const fz_stext_line* line, const fz_stext_line* nextLine, const fz_stext_block* block) {
    if (!line || !nextLine || !block) {
        return false;
    }
    float h = StextLineHeight(line);
    float gap = nextLine->bbox.y0 - line->bbox.y1;
    // Same-paragraph wraps sit close together; larger gaps are paragraph
    // spacing. Negative gap = overlapping/tight lines still soft.
    // Threshold ~0.55h: observed soft gaps ~2.3–2.7 on 8–10pt body text,
    // paragraph gaps ~4+ (see FB2 #5793 samples).
    if (gap > h * 0.55f) {
        return false;
    }
    // Soft wraps usually fill most of the block width; a short line is the end
    // of a paragraph (or a title), so keep a hard newline after it. Unless it is
    // ragged-right text: the next line's first word didn't fit after it and the
    // line doesn't end a sentence or a statement (code).
    float blockW = block->bbox.x1 - block->bbox.x0;
    float lineW = line->bbox.x1 - line->bbox.x0;
    if (blockW > 1.f && lineW < blockW * 0.82f) {
        float room = block->bbox.x1 - line->bbox.x1;
        float spaceW = h * 0.3f;
        bool nextWordFits = room > FirstWordWidth(nextLine) + spaceW;
        if (nextWordFits || EndsSentence(line)) {
            return false;
        }
    }
    // New paragraphs often start with a larger left indent (text-indent).
    float dx = nextLine->bbox.x0 - line->bbox.x0;
    return dx <= h * 0.4f;
}

// Unicode hyphens MuPDF treats as dehyphenation candidates (fz_is_unicode_hyphen).
static bool IsUnicodeHyphenRune(int c) {
    return c == '-' || c == 0xAD || c == 0x2010 || c == 0x2011;
}

// First non-space character of line, 0 if it has none.
static int FirstRune(const fz_stext_line* line) {
    for (fz_stext_char* c = line->first_char; c; c = c->next) {
        if (c->c != ' ' && c->c != '\t') {
            return c->c;
        }
    }
    return 0;
}

// Chinese and Japanese put no spaces between words, so a wrap in their text
// stands for nothing. Korean does use spaces.
static bool IsUnspacedCjk(int c) {
    bool isHangul = (c >= 0x3130 && c <= 0x318F) || (c >= 0xFFA0 && c <= 0xFFDC);
    bool isCjk = (c >= 0x2E80 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE4F) ||
                 (c >= 0xFF00 && c <= 0xFFEF) || (c >= 0x20000 && c <= 0x3FFFF);
    return isCjk && !isHangul;
}

// The invisible text of a scan: ours (output-pdfocr.c) and Tesseract's PDFs
// both use this font.
static bool IsOcrLine(const fz_stext_line* line) {
    const fz_stext_char* c = line->first_char;
    bool isHorizontal = line->wmode == 0 && line->dir.x > 0.99f;
    return c && c->font && isHorizontal && str::Contains(Str(c->font->name), StrL("GlyphLessFont"));
}

static bool StartsListItem(const fz_stext_line* line) {
    int digits = 0;
    for (fz_stext_char* c = line->first_char; c; c = c->next) {
        int r = c->c;
        if (digits == 0 && (r == ' ' || r == '\t')) {
            continue;
        }
        if (r >= '0' && r <= '9') {
            digits++;
            continue;
        }
        bool isBullet = r == 0x2022 || r == 0x25CF || r == 0x25A0 || r == '-' || r == '*';
        bool isMark = digits > 0 ? (r == '.' || r == ')') : isBullet;
        return isMark && c->next && c->next->c == ' ';
    }
    return false;
}

// A line of a scan that wraps into next.
struct OcrWrap {
    const fz_stext_line* line = nullptr;
    const fz_stext_line* next = nullptr;
};

static void CollectOcrLines(const fz_stext_block* block, Vec<const fz_stext_line*>& lines) {
    for (; block; block = block->next) {
        if (block->type == FZ_STEXT_BLOCK_STRUCT && block->u.s.down) {
            CollectOcrLines(block->u.s.down->first_block, lines);
        }
        if (block->type != FZ_STEXT_BLOCK_TEXT) {
            continue;
        }
        for (const fz_stext_line* l = block->u.t.first_line; l; l = l->next) {
            if (IsOcrLine(l)) {
                VecAppend(lines, l);
            }
        }
    }
}

static float MedianOf(Vec<float>& v) {
    int n = len(v);
    if (n == 0) {
        return 0;
    }
    std::sort(v.begin(), v.end());
    return v[n / 2];
}

static float LineCenterY(const fz_stext_line* line) {
    return (line->bbox.y0 + line->bbox.y1) / 2;
}

// OCR sizes a line by its ink: without descenders it is a quarter lower, so
// MuPDF and IsSoftLineBreak take the space around it for a paragraph gap.
// Compare the distance between lines with the usual one on the page instead.
static void FindOcrWraps(const fz_stext_block* first, Vec<OcrWrap>& wraps) {
    Vec<const fz_stext_line*> lines;
    CollectOcrLines(first, lines);
    int n = len(lines);
    if (n < 2) {
        return;
    }
    Vec<float> sizes;
    for (const fz_stext_line* l : lines) {
        VecAppend(sizes, StextLineHeight(l));
    }
    float em = MedianOf(sizes);
    constexpr float kMinStep = 0.6f;
    constexpr float kMaxStep = 2.4f;
    Vec<float> steps;
    for (int i = 1; i < n; i++) {
        float step = LineCenterY(lines[i]) - LineCenterY(lines[i - 1]);
        if (step > em * kMinStep && step < em * kMaxStep) {
            VecAppend(steps, step);
        }
    }
    float pitch = MedianOf(steps);
    if (pitch <= 0) {
        return;
    }

    auto follows = [&](const fz_stext_line* a, const fz_stext_line* b) {
        float step = LineCenterY(b) - LineCenterY(a);
        if (step < pitch * 0.7f || step > pitch * 1.3f) {
            return false;
        }
        float ha = StextLineHeight(a);
        float hb = StextLineHeight(b);
        if (std::max(ha, hb) > std::min(ha, hb) * 1.6f) {
            return false;
        }
        // b may start left of a, which is a paragraph's indented first line,
        // but not right of it: that starts a paragraph
        float dx = b->bbox.x0 - a->bbox.x0;
        return dx <= em * 0.6f && dx >= -em * 4 && !StartsListItem(b);
    };

    int i = 0;
    while (i < n) {
        // [i, end) are evenly spaced lines of one column
        int end = i + 1;
        float left = lines[i]->bbox.x0;
        float right = lines[i]->bbox.x1;
        while (end < n && follows(lines[end - 1], lines[end])) {
            left = std::min(left, lines[end]->bbox.x0);
            right = std::max(right, lines[end]->bbox.x1);
            end++;
        }
        for (; i + 1 < end; i++) {
            const fz_stext_line* line = lines[i];
            const fz_stext_line* next = lines[i + 1];
            bool isFull = line->bbox.x1 - left >= (right - left) * 0.82f;
            if (!isFull) {
                // ragged right, see IsSoftLineBreak. A capital more likely
                // starts a list entry or a sentence of its own
                float room = right - line->bbox.x1;
                bool nextWordFits = room > FirstWordWidth(next) + em * 0.3f;
                int rune = FirstRune(next);
                if (nextWordFits || EndsSentence(line) || fz_tolower(rune) != rune) {
                    continue;
                }
            }
            VecAppend(wraps, OcrWrap{line, next});
        }
        i = end;
    }
}

// Drop a trailing hyphen used for line wrapping before joining the next line
// so "some-\\nthing" becomes "something" (#5793, #1189). Handles multi-byte
// UTF-8 hyphens (U+00AD soft hyphen, U+2010/U+2011), not just ASCII '-'.
static void MaybeDropTrailingSoftHyphen(str::Builder& s, Vec<GlyphBox>& boxes) {
    if (len(s) == 0 || len(boxes) == 0) {
        return;
    }
    Str text = ToStr(s);
    int byteIdx = text.len;
    int c = Utf8CodepointPrev(text, byteIdx);
    if (!IsUnicodeHyphenRune(c)) {
        return;
    }
    // Truncate builder to before the last codepoint.
    int dropBytes = text.len - byteIdx;
    while (dropBytes-- > 0) {
        s.RemoveLast();
    }
    VecRemoveLast(boxes);
}

// Letter after which a right-to-left line's leading space is drawn, or null.
// SOLIDWORKS writes the space first but draws it after a word (#6576).
static fz_stext_char* MovedSpaceAfter(const fz_stext_line* line) {
    fz_stext_char* space = line->first_char;
    if (!space || space->c != ' ') {
        return nullptr;
    }
    fz_stext_char* first = space->next;
    if (!first || !IsRtlCodepoint(first->c)) {
        return nullptr;
    }

    // drawn right of the first letter, i.e. where a leading space belongs
    fz_rect sr = fz_rect_from_quad(space->quad);
    float tolerance = std::max(space->size, 1.f) * 0.1f;
    if (sr.x0 >= fz_rect_from_quad(first->quad).x1 - tolerance) {
        return nullptr;
    }

    // the letter whose left edge the space touches
    for (fz_stext_char* c = first; c; c = c->next) {
        if (c->c == ' ' || c->c == 0xAD) {
            continue;
        }
        fz_rect r = fz_rect_from_quad(c->quad);
        if (fabsf(r.x0 - sr.x1) <= tolerance) {
            return c;
        }
    }
    return nullptr;
}

static void AppendStextTextBlock(const fz_stext_block* block, str::Builder& content, Vec<GlyphBox>& boxes,
                                 Vec<SeenGlyph>& seen, Str hardLineSep, Str softLineSep, const Vec<OcrWrap>& ocrWraps,
                                 int& nextOcrWrap) {
    fz_stext_line* line = block->u.t.first_line;
    while (line) {
        fz_stext_char* spaceAfter = MovedSpaceAfter(line);

        // Walk each line so tracking spaces can be dropped (issue #5627:
        // Turkish PDFs that space every syllable).
        fz_stext_char* c = line->first_char;
        while (c) {
            // emitted after spaceAfter instead
            if (spaceAfter && c == line->first_char) {
                c = c->next;
                continue;
            }
            int rune = c->c;
            // Soft hyphens (U+00AD) are never typed by the user; drop them
            // so search for "softhyphen" matches text that contains SHY
            // mid-word (issue #1189). End-of-line hard hyphens are dropped
            // when joining via MaybeDropTrailingSoftHyphen below.
            if (rune == 0xAD) {
                c = c->next;
                continue;
            }
            bool isWs = rune > 0 && rune <= 0x7f && str::IsWs((char)rune);
            if (isWs) {
                fz_stext_char* nextNonSpace = c->next;
                while (nextNonSpace) {
                    int nr = nextNonSpace->c;
                    bool nWs = nr > 0 && nr <= 0x7f && str::IsWs((char)nr);
                    if (!nWs) {
                        break;
                    }
                    nextNonSpace = nextNonSpace->next;
                }
                if (IsTrackingSpace(c, nextNonSpace)) {
                    c = c->next;
                    continue;
                }
            }
            AddCharUtf8(line, c, content, boxes, seen);
            if (c == spaceAfter) {
                AddCharUtf8(line, line->first_char, content, boxes, seen);
            }
            c = c->next;
        }
        // Soft-join reflow lines within a paragraph for better copy (#5793);
        // keep a hard newline between paragraphs / blocks.
        // Dehyphenation (#1189): when MuPDF marked the line JOINED (EOL
        // hyphen + DEHYPHENATE), or we soft-break after a trailing hyphen,
        // drop the hyphen and join with no separator so "hyphen-\\nated"
        // becomes searchable as "hyphenated". Plain soft wraps still get a
        // space.
        const fz_stext_line* nextLine = line->next;
        // the wraps are in page order; the next line can be in the next block
        bool ocrWrap = nextOcrWrap < len(ocrWraps) && ocrWraps[nextOcrWrap].line == line;
        if (ocrWrap) {
            nextLine = ocrWraps[nextOcrWrap].next;
            nextOcrWrap++;
        }
        bool dehyphen = nextLine && (line->flags & FZ_STEXT_LINE_FLAGS_JOINED) != 0;
        int reflow = line->flags & (FZ_STEXT_LINE_FLAGS_REFLOW_JOIN | FZ_STEXT_LINE_FLAGS_REFLOW_SPACE |
                                    FZ_STEXT_LINE_FLAGS_REFLOW_HARD);
        if (reflow) {
            if (reflow != FZ_STEXT_LINE_FLAGS_REFLOW_JOIN) {
                AddLineSepUtf8(content, boxes, reflow == FZ_STEXT_LINE_FLAGS_REFLOW_SPACE ? softLineSep : hardLineSep);
            }
        } else if (dehyphen || ocrWrap || (nextLine && IsSoftLineBreak(line, nextLine, block))) {
            int last = 0;
            {
                Str cur = ToStr(content);
                if (cur && cur.len > 0) {
                    int bi = cur.len;
                    last = Utf8CodepointPrev(cur, bi);
                }
            }
            bool hadHyphen = IsUnicodeHyphenRune(last);
            if (dehyphen || hadHyphen) {
                MaybeDropTrailingSoftHyphen(content, boxes);
                // no separator: dehyphenated word continues on next line
            } else if (IsUnspacedCjk(last) || IsUnspacedCjk(FirstRune(nextLine))) {
                // no separator: Chinese and Japanese wrap between any two characters
            } else {
                AddLineSepUtf8(content, boxes, softLineSep);
            }
        } else {
            AddLineSepUtf8(content, boxes, hardLineSep);
        }
        // each line has independent glyph positions; reset duplicate detection
        VecReset(seen);
        line = line->next;
    }
}

static void AppendStextBlocks(fz_stext_block* block, str::Builder& content, Vec<GlyphBox>& boxes, Vec<SeenGlyph>& seen,
                              Str hardLineSep, Str softLineSep, const Vec<OcrWrap>& ocrWraps, int& nextOcrWrap) {
    while (block) {
        if (block->type == FZ_STEXT_BLOCK_TEXT) {
            AppendStextTextBlock(block, content, boxes, seen, hardLineSep, softLineSep, ocrWraps, nextOcrWrap);
        } else if (block->type == FZ_STEXT_BLOCK_STRUCT && block->u.s.down) {
            // Tagged-PDF structure nodes; MuPDF's do_as_text walks these too.
            // They only appear when FZ_STEXT_COLLECT_STRUCTURE is set (#4859).
            AppendStextBlocks(block->u.s.down->first_block, content, boxes, seen, hardLineSep, softLineSep, ocrWraps,
                              nextOcrWrap);
        }
        block = block->next;
    }
}

static Str FzTextPageToUtf8(fz_stext_page* text, Rect** coordsOut, QuadF** quadsOut = nullptr,
                            const fz_matrix* geometry = nullptr) {
    Str hardLineSep = StrL("\n");
    Str softLineSep = StrL(" ");
    str::Builder content;
    Vec<GlyphBox> boxes;
    Vec<SeenGlyph> seen;

    Vec<OcrWrap> ocrWraps;
    FindOcrWraps(text->first_block, ocrWraps);
    int nextOcrWrap = 0;
    AppendStextBlocks(text->first_block, content, boxes, seen, hardLineSep, softLineSep, ocrWraps, nextOcrWrap);

    if (ReportIf(Utf8CodepointCount(ToStr(content)) != len(boxes))) {
        if (coordsOut) {
            *coordsOut = nullptr;
        }
        if (quadsOut) {
            *quadsOut = nullptr;
        }
        return {};
    }

    int n = len(boxes);
    if (geometry) {
        for (auto& box : boxes) {
            if (box.quad.IsEmpty()) {
                continue;
            }
            const auto& q = box.quad;
            fz_quad quad = {{q.ul.x, q.ul.y}, {q.ur.x, q.ur.y}, {q.ll.x, q.ll.y}, {q.lr.x, q.lr.y}};
            quad = fz_transform_quad(quad, *geometry);
            box.quad = QuadFromFz(quad);
            box.rect = ToRectF(fz_rect_from_quad(quad)).Round();
        }
    }
    if (coordsOut) {
        if (n > 0) {
            Rect* rects = AllocArray<Rect>(n);
            for (int i = 0; i < n; i++) {
                rects[i] = boxes[i].rect;
            }
            *coordsOut = rects;
        } else {
            *coordsOut = nullptr;
        }
    }
    if (quadsOut) {
        // quads (32 bytes/glyph, cached for the engine's lifetime) only add
        // information over coords for rotated text; consumers fall back to
        // coords when null, so skip them for the common all-upright page
        bool hasRotated = false;
        for (int i = 0; !hasRotated && i < n; i++) {
            hasRotated = boxes[i].quad.IsRotated();
        }
        if (hasRotated) {
            QuadF* quads = AllocArray<QuadF>(n);
            for (int i = 0; i < n; i++) {
                quads[i] = boxes[i].quad;
            }
            *quadsOut = quads;
        } else {
            *quadsOut = nullptr;
        }
    }
    return content.TakeStr();
}

static fz_stext_options NewTextPageOptions(int flags = 0) {
    fz_stext_options opts{};
    // Font ascender/descender boxes, like 3.6.1: FZ_STEXT_ACCURATE_BBOXES uses
    // tight glyph ink, so a word such as "compass" (no d/h/l) has almost no
    // padding above the letters. DEHYPHENATE: mark end-of-line hyphens as
    // soft joins so FzTextPageToUtf8 can drop them and stitch
    // "hyphen-\\nated" into "hyphenated" for search (issue #1189).
    opts.flags = flags | FZ_STEXT_DEHYPHENATE;
    return opts;
}

struct Utf8PageText {
    Str text;
    int len = 0;
    int* codepoints = nullptr;
    int* byteOffsets = nullptr;
};

static Utf8PageText MakeUtf8PageTextTemp(Str text) {
    Utf8PageText res;
    res.text = text;
    int maxCodepoints = text ? text.len : 0;
    res.codepoints = AllocArrayTemp<int>(maxCodepoints + 1);
    res.byteOffsets = AllocArrayTemp<int>(maxCodepoints + 1);
    int byteIdx = 0;
    while (text && byteIdx < text.len) {
        int n = 0;
        res.byteOffsets[res.len] = byteIdx;
        res.codepoints[res.len] = Utf8CodepointAtByte(text, byteIdx, &n);
        byteIdx += n > 0 ? n : 1;
        res.len++;
    }
    res.byteOffsets[res.len] = text ? text.len : 0;
    return res;
}

static int RuneAt(Utf8PageText pageText, int off) {
    if (off < 0 || off >= pageText.len) {
        return 0;
    }
    return pageText.codepoints[off];
}

// not isdigit(): a code point above 255 is out of its range
static bool RuneIsDigit(int c) {
    return c >= '0' && c <= '9';
}

static Str SliceByRuneOff(Utf8PageText pageText, int startOff, int endOff) {
    startOff = limitValue(startOff, 0, pageText.len);
    endOff = limitValue(endOff, startOff, pageText.len);
    int startByte = pageText.byteOffsets[startOff];
    int endByte = pageText.byteOffsets[endOff];
    return Str(pageText.text.s + startByte, endByte - startByte);
}

static bool StartsWithAscii(Utf8PageText pageText, int off, const char* s) {
    for (; *s; s++, off++) {
        if (RuneAt(pageText, off) != (u8)*s) {
            return false;
        }
    }
    return true;
}

static bool ContainsAsciiChar(Str chars, int c) {
    if (c < 0 || c > 0x7f) {
        return false;
    }
    for (int i = 0; i < chars.len; i++) {
        if ((u8)chars.s[i] == c) {
            return true;
        }
    }
    return false;
}

static int IndexOfRune(Utf8PageText pageText, int startOff, int endOff, int c) {
    for (int i = startOff; i < endOff; i++) {
        if (RuneAt(pageText, i) == c) {
            return i;
        }
    }
    return -1;
}

static bool IsAlphaNumRune(int c) {
    return c >= 0 && c <= 0xffff && IsAlNumW(c);
}

static bool IsWhitespaceRune(int c) {
    return c >= 0 && c <= 0xffff && wstr::IsWs((WCHAR)c);
}

// True when the glyph at posOff is a newline that continues a URL started at
// startOff. Wrapped URLs end in a non-alphanumeric, resume slightly below and
// to the left of the previous line's end, and do not start a new column
// (issue #2239: a two-column table glued "Languagehat" onto archive.org/).
static bool LinkifyCheckMultiline(Utf8PageText pageText, int startOff, int posOff, Rect* coords) {
    int pageLen = pageText.len;
    if (startOff < 0 || startOff >= posOff || posOff <= 0 || posOff >= pageLen || (posOff + 1) >= pageLen) {
        return false;
    }
    if ('\n' != RuneAt(pageText, posOff)) {
        return false;
    }
    if (IsAlphaNumRune(RuneAt(pageText, posOff - 1)) || IsWhitespaceRune(RuneAt(pageText, posOff + 1))) {
        return false;
    }
    if (StartsWithAscii(pageText, posOff + 1, "http")) {
        return false;
    }
    Rect next = coords[posOff + 1];
    Rect last = coords[posOff - 1];
    Rect first = coords[startOff];
    // stext glyph boxes use page space with y growing down.
    if (next.BR().y <= last.y) {
        return false;
    }
    if ((float)next.y > (float)last.BR().y + ((float)last.dy * 1.5f)) {
        return false;
    }
    if (next.x >= last.BR().x) {
        return false;
    }
    // Continuation stays near the URL's left edge. The next row of a
    // left-hand column starts much further left than that.
    float slack = (float)last.dy * 1.5f;
    if (first.dx > 0) {
        slack = std::max(slack, (float)first.dx * 3);
    }
    if ((float)next.x < (float)first.x - slack) {
        return false;
    }
    return (float)next.dy >= (float)last.dy * 0.85f && (float)next.dy <= (float)last.dy * 1.2f;
}

static bool EndsURL(int c) {
    if (c == 0 || IsWhitespaceRune(c)) {
        return true;
    }
    // https://github.com/sumatrapdfreader/sumatrapdf/issues/1313
    // 0xff0c is ","
    return c == 0xff0c;
}

static bool EndsDoi(int c) {
    return EndsURL(c) || c == '"' || c == '<' || c == '>';
}

// Trim trailing punctuation that likely belongs to surrounding sentence text, not
// the link. `trimChars` lists chars to strip; when trimRepeat is false, at most
// one char is removed. When trimCloseParen is true, a trailing ')' is also
// stripped unless the span contains an opening '(' before it.
static int LinkifyTrimTrailingPunctOff(int startOff, int endOff, Str trimChars, bool trimRepeat, bool trimCloseParen,
                                       Utf8PageText pageText) {
    for (;;) {
        if (endOff <= startOff) {
            break;
        }
        int c = RuneAt(pageText, endOff - 1);
        if (ContainsAsciiChar(trimChars, c)) {
            endOff--;
            if (!trimRepeat) {
                break;
            }
            continue;
        }
        if (trimCloseParen && ')' == c) {
            if (IndexOfRune(pageText, startOff, endOff, '(') < 0) {
                endOff--;
                if (!trimRepeat) {
                    break;
                }
                continue;
            }
        }
        break;
    }
    return endOff;
}

static int LinkifyFindEndOff(int startOff, int prevChar, Utf8PageText pageText) {
    int pageEnd = pageText.len;
    int endOff = startOff;
    while (endOff < pageEnd && !EndsURL(RuneAt(pageText, endOff))) {
        endOff++;
    }
    endOff = LinkifyTrimTrailingPunctOff(startOff, endOff, StrL(",.?!"), false, true, pageText);

    // cut the link at the first quotation mark, if it's also preceded by one
    if ('"' == prevChar || '\'' == prevChar) {
        int quoteOff = IndexOfRune(pageText, startOff, endOff, prevChar);
        if (quoteOff >= 0) {
            endOff = quoteOff;
        }
    }

    return endOff;
}

static int LinkifyMultilineText(LinkRectList* list, Utf8PageText pageText, int startOff, int nextOff, Rect* coords) {
    int lastIx = len(list->coords) - 1;
    TempStr uri = list->links[lastIx];
    int endOff = nextOff;
    bool multiline = false;

    do {
        int prevChar = startOff > 0 ? RuneAt(pageText, startOff - 1) : ' ';
        endOff = LinkifyFindEndOff(nextOff, prevChar, pageText);
        multiline = LinkifyCheckMultiline(pageText, startOff, endOff, coords);

        Str part = SliceByRuneOff(pageText, nextOff, endOff);
        uri = str::JoinTemp(uri, part);
        Rect bbox = coords[nextOff].Union(coords[endOff - 1]);
        VecAppend(list->coords, ToFzRect(ToRectF(bbox)));

        nextOff = endOff + 1;
    } while (multiline);

    // update the link URL for all partial links
    list->links.SetAt(lastIx, uri);
    for (int i = lastIx + 1; i < len(list->coords); i++) {
        list->links.Append(uri);
    }

    return endOff;
}

// cf. http://weblogs.mozillazine.org/gerv/archives/2011/05/html5_email_address_regexp.html
static inline bool IsEmailUsernameChar(int c) {
    // explicitly excluding the '/' from the list, as it is more
    // often part of a URL or path than of an email address
    return IsAlphaNumRune(c) || ContainsAsciiChar(StrL(".!#$%&'*+=?^_`{|}~-"), c);
}
static inline bool IsEmailDomainChar(int c) {
    return IsAlphaNumRune(c) || '-' == c;
}

static int LinkifyFindEmailOff(Utf8PageText pageText, int atOff) {
    int startOff = atOff;
    while (startOff > 0 && IsEmailUsernameChar(RuneAt(pageText, startOff - 1))) {
        startOff--;
    }
    return startOff != atOff ? startOff : -1;
}

static int LinkifyEmailAddressOff(int startOff, Utf8PageText pageText) {
    int pageEnd = pageText.len;
    int endOff = startOff;
    while (endOff < pageEnd && IsEmailUsernameChar(RuneAt(pageText, endOff))) {
        endOff++;
    }
    if (endOff == startOff || endOff >= pageEnd || RuneAt(pageText, endOff) != '@' || (endOff + 1) >= pageEnd ||
        !IsEmailDomainChar(RuneAt(pageText, endOff + 1))) {
        return -1;
    }
    for (endOff++; endOff < pageEnd && IsEmailDomainChar(RuneAt(pageText, endOff)); endOff++) {
        ;
    }
    if (endOff >= pageEnd || '.' != RuneAt(pageText, endOff) || (endOff + 1) >= pageEnd ||
        !IsEmailDomainChar(RuneAt(pageText, endOff + 1))) {
        return -1;
    }
    do {
        for (endOff++; endOff < pageEnd && IsEmailDomainChar(RuneAt(pageText, endOff)); endOff++) {
            ;
        }
    } while (endOff < pageEnd && '.' == RuneAt(pageText, endOff) && (endOff + 1) < pageEnd &&
             IsEmailDomainChar(RuneAt(pageText, endOff + 1)));
    return endOff;
}

// Detect a printed DOI ("10." + 4-9 digit registrant + "/" + non-empty suffix),
// e.g. "10.1109/WICSA.2015.29". `start` must point at the leading '1'. Returns
// the end ptr (exclusive) past the suffix, or nullptr if `start` is not a DOI.
// The suffix runs to the first EndsDoi() terminator (whitespace, fullwidth
// comma) or quote/angle bracket; trailing sentence punctuation is trimmed.
static int LinkifyFindDoiEndOff(int startOff, Utf8PageText pageText) {
    if (!StartsWithAscii(pageText, startOff, "10.")) {
        return -1;
    }
    int p = startOff + 3;
    int regStart = p;
    int pageEnd = pageText.len;
    while (p < pageEnd && RuneIsDigit(RuneAt(pageText, p))) {
        p++;
    }
    int regLen = p - regStart;
    if (regLen < 4 || regLen > 9 || p >= pageEnd || RuneAt(pageText, p) != '/') {
        return -1;
    }
    p++; // skip '/'
    int suffixStart = p;
    while (p < pageEnd && !EndsDoi(RuneAt(pageText, p))) {
        p++;
    }
    if (p == suffixStart) {
        return -1;
    }
    p = LinkifyTrimTrailingPunctOff(suffixStart, p, StrL(".,;:!)]}'"), true, false, pageText);
    if (p == suffixStart) {
        return -1;
    }
    return p;
}

// caller needs to delete the result
// TODO: return Vec<IPageElement*> directly
static LinkRectList* LinkifyText(Utf8PageText pageText, Rect* coords) {
    LinkRectList* list = new LinkRectList;
    int pageEnd = pageText.len;

    for (int startOff = 0; startOff < pageEnd;) {
        int endOff = -1;
        bool multiline = false;
        Str protocol;

        int startChar = RuneAt(pageText, startOff);
        int prevChar = startOff > 0 ? RuneAt(pageText, startOff - 1) : ' ';
        if ('@' == startChar) {
            // potential email address without mailto:
            int emailOff = LinkifyFindEmailOff(pageText, startOff);
            endOff = emailOff >= 0 ? LinkifyEmailAddressOff(emailOff, pageText) : -1;
            protocol = StrL("mailto:");
            if (endOff >= 0) {
                startOff = emailOff;
            }
        } else if (prevChar == '/' || IsAlphaNumRune(prevChar)) {
            // hyperlinks must not be preceded by a slash (indicates a different protocol)
            // or an alphanumeric character (indicates part of a different protocol)
        } else if ('h' == startChar && (StartsWithAscii(pageText, startOff, "http://") ||
                                        StartsWithAscii(pageText, startOff, "https://"))) {
            endOff = LinkifyFindEndOff(startOff, prevChar, pageText);
            multiline = LinkifyCheckMultiline(pageText, startOff, endOff, coords);
        } else if ('w' == startChar && StartsWithAscii(pageText, startOff, "www.")) {
            endOff = LinkifyFindEndOff(startOff, prevChar, pageText);
            multiline = LinkifyCheckMultiline(pageText, startOff, endOff, coords);
            protocol = StrL("http://");
            // ignore www. links without a top-level domain
            int dotOff = IndexOfRune(pageText, startOff + 5, endOff, '.');
            if (endOff - startOff <= 4 || (!multiline && dotOff < 0)) {
                endOff = -1;
            }
        } else if ('m' == startChar && StartsWithAscii(pageText, startOff, "mailto:")) {
            endOff = LinkifyEmailAddressOff(startOff + 7, pageText);
        } else if ('1' == startChar) {
            endOff = LinkifyFindDoiEndOff(startOff, pageText);
            if (endOff >= 0) {
                // a plain-text DOI ("10.1109/...") -> https://doi.org/<doi>
                protocol = StrL("https://doi.org/");
            }
        }
        if (endOff < 0) {
            startOff++;
            continue;
        }

        Str part = SliceByRuneOff(pageText, startOff, endOff);
        Str uri = part;
        if (protocol) {
            uri = str::JoinTemp(protocol, part);
        }
        list->links.Append(uri);
        Rect bbox = coords[startOff].Union(coords[endOff - 1]);
        VecAppend(list->coords, ToFzRect(ToRectF(bbox)));
        if (multiline) {
            endOff = LinkifyMultilineText(list, pageText, startOff, endOff + 1, coords);
        }

        startOff = endOff;
    }

    return list;
}

enum class PixelOrder {
    Rgb,
    Bgr,
};

// try to produce an 8-bit palette for saving some memory
#if OS_WIN
static RenderedBitmap* TryRenderAsPaletteImage(fz_pixmap* pixmap, PixelOrder order) {
    int w = pixmap->w;
    int h = pixmap->h;
    int stride = ((w + 3) / 4) * 4;

    size_t sz = sizeof(BITMAPINFO) + (255 * sizeof(RGBQUAD));
    auto* bmi = (BITMAPINFO*)AllocArrayTemp<u8>((int)sz);
    if (!bmi) {
        return nullptr;
    }
    BITMAPINFOHEADER* bmih = &bmi->bmiHeader;
    bmih->biSize = sizeof(*bmih);
    bmih->biWidth = w;
    bmih->biHeight = -h;
    bmih->biPlanes = 1;
    bmih->biCompression = BI_RGB;
    bmih->biBitCount = 8;
    bmih->biSizeImage = h * stride;
    bmih->biClrUsed = 256;

    void* data = nullptr;
    HANDLE hMap = CreateFileMapping(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, bmih->biSizeImage, nullptr);
    HBITMAP hbmp = CreateDIBSection(nullptr, bmi, DIB_RGB_COLORS, &data, hMap, 0);
    if (!hbmp) {
        if (hMap) {
            CloseHandle(hMap);
        }
        return nullptr;
    }

    u32* palette = (u32*)bmi->bmiColors;

    // open-addressed hash table for color -> palette index lookup.
    // key is RGB in source byte order (R | G<<8 | B<<16); empty slot = -1.
    // kHashSize = 1,024 slots (4x the 256 max palette entries -> load factor <= 25%).
    // hashIdx is 1,024 * 2 = 2,048 bytes; hashKey is 1,024 * 4 = 4,096 bytes; 6 KB total on the stack.
    constexpr int kHashBits = 10;
    constexpr int kHashSize = 1 << kHashBits;
    constexpr u32 kHashMask = kHashSize - 1;
    i16 hashIdx[kHashSize];
    u32 hashKey[kHashSize];
    memset(hashIdx, 0xFF, sizeof(hashIdx));

    u8* dest = (u8*)data;
    u8* source = pixmap->samples;
    int paletteSize = 0;
    int padding = stride - w;
    // sentinel that can't equal any masked pixel (alpha bits would be 0)
    u32 lastPx = 0xFFFFFFFFu;
    int lastIdx = 0;

    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            u32 px = *(u32*)source & 0x00FFFFFFu;
            source += 4;

            if (px == lastPx) {
                *dest++ = (u8)lastIdx;
                continue;
            }

            u32 slot = (px * 2654435761u) >> (32 - kHashBits);
            int k;
            for (;;) {
                int idx = hashIdx[slot];
                if (idx < 0) {
                    if (paletteSize >= 256) {
                        DeleteObject(hbmp);
                        if (hMap) {
                            CloseHandle(hMap);
                        }
                        return {};
                    }
                    k = paletteSize++;
                    hashKey[slot] = px;
                    hashIdx[slot] = (i16)k;
                    // palette is BGR0 (RGBQUAD layout): a BGRA source matches, RGBA swaps R and B
                    palette[k] =
                        order == PixelOrder::Bgr ? px : ((px & 0xFFu) << 16) | (px & 0xFF00u) | ((px >> 16) & 0xFFu);
                    break;
                }
                if (hashKey[slot] == px) {
                    k = idx;
                    break;
                }
                slot = (slot + 1) & kHashMask;
            }
            lastPx = px;
            lastIdx = k;
            *dest++ = (u8)k;
        }
        dest += padding;
    }

    bmih->biClrUsed = paletteSize;
    // CreateDIBSection snapshotted the (empty) color table at call time, so push the
    // palette we just built into the DIB now via SetDIBColorTable.
    HDC hdc = CreateCompatibleDC(nullptr);
    if (hdc) {
        HGDIOBJ oldBmp = SelectObject(hdc, hbmp);
        SetDIBColorTable(hdc, 0, paletteSize, (RGBQUAD*)palette);
        SelectObject(hdc, oldBmp);
        DeleteDC(hdc);
    }
    return new RenderedBitmap(hbmp, Size(w, h), hMap);
}
#endif

// had to create a copy of fz_convert_pixmap to ensure we always get the alpha
static fz_pixmap* FzConvertPixmap2(fz_context* ctx, fz_pixmap* pix, fz_colorspace* ds, fz_colorspace* prf,
                                   fz_default_colorspaces* default_cs, fz_color_params color_params, int keep_alpha) {
    fz_pixmap* cvt;

    if (!ds && !keep_alpha) {
        fz_throw(ctx, FZ_ERROR_GENERIC, "cannot both throw away and keep alpha");
    }

    cvt = fz_new_pixmap(ctx, ds, pix->w, pix->h, pix->seps, keep_alpha);

    cvt->xres = pix->xres;
    cvt->yres = pix->yres;
    cvt->x = pix->x;
    cvt->y = pix->y;
    if (pix->flags & FZ_PIXMAP_FLAG_INTERPOLATE) {
        cvt->flags |= FZ_PIXMAP_FLAG_INTERPOLATE;
    } else {
        cvt->flags &= ~FZ_PIXMAP_FLAG_INTERPOLATE;
    }

    fz_try(ctx) {
        fz_convert_pixmap_samples(ctx, pix, cvt, prf, default_cs, color_params, 1);
    }
    fz_catch(ctx) {
        fz_drop_pixmap(ctx, cvt);
        fz_rethrow(ctx);
    }

    return cvt;
}

static fz_pixmap* NewBgrPixmap(fz_context* ctx, fz_pixmap* pixmap) {
    fz_pixmap* res = nullptr;
    fz_var(res);

    fz_try(ctx) {
        res = FzConvertPixmap2(ctx, pixmap, fz_device_bgr(ctx), nullptr, nullptr, fz_default_color_params, 1);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return nullptr;
    }
    if (!res || !res->samples) {
        if (res) {
            fz_drop_pixmap(ctx, res);
        }
        return nullptr;
    }
    return res;
}

#if OS_WIN
// preserveAlpha: palettizing drops the alpha channel, so skip it when the
// caller needs transparent holes to composite over the canvas (issue #1809).
static RenderedBitmap* NewRenderedFzPixmap(fz_context* ctx, fz_pixmap* pixmap, bool preserveAlpha = false) {
    if (!pixmap) {
        return nullptr;
    }
    if (!preserveAlpha && pixmap->n == 4 && fz_colorspace_is_rgb(ctx, pixmap->colorspace)) {
        RenderedBitmap* res = TryRenderAsPaletteImage(pixmap, PixelOrder::Rgb);
        if (res) {
            return res;
        }
    }

    auto* bmi = (BITMAPINFO*)AllocArrayTemp<u8>(sizeofi(BITMAPINFO) + (255 * sizeofi(RGBQUAD)));

    fz_pixmap* bgrPixmap = NewBgrPixmap(ctx, pixmap);
    if (!bgrPixmap) {
        return nullptr;
    }

    int w = bgrPixmap->w;
    int h = bgrPixmap->h;
    int n = bgrPixmap->n;
    int imgSize = (int)bgrPixmap->stride * h;
    int bitsCount = n * 8;

    BITMAPINFOHEADER* bmih = &bmi->bmiHeader;
    bmih->biSize = sizeof(*bmih);
    bmih->biWidth = w;
    bmih->biHeight = -h;
    bmih->biPlanes = 1;
    bmih->biCompression = BI_RGB;
    bmih->biBitCount = bitsCount;
    bmih->biSizeImage = imgSize;
    bmih->biClrUsed = 0;

    void* data = nullptr;
    HANDLE hFile = INVALID_HANDLE_VALUE;
    DWORD fl = PAGE_READWRITE;
    HANDLE hMap = CreateFileMappingW(hFile, nullptr, fl, 0, imgSize, nullptr);
    uint usage = DIB_RGB_COLORS;
    HBITMAP hbmp = CreateDIBSection(nullptr, bmi, usage, &data, hMap, 0);
    if (data) {
        u8* samples = bgrPixmap->samples;
        memcpy(data, samples, imgSize);
    }
    fz_drop_pixmap(ctx, bgrPixmap);
    if (!hbmp) {
        if (hMap) {
            CloseHandle(hMap);
        }
        return nullptr;
    }
    // return a RenderedBitmap even if hbmp is nullptr so that callers can
    // distinguish rendering errors from GDI resource exhaustion
    // (and in the latter case retry using smaller target rectangles)
    return new RenderedBitmap(hbmp, Size(w, h), hMap);
}
#endif

// A page render paints straight into the BGRA Pixmap the cache keeps, through
// a mupdf pixmap that borrows its memory. The finished page then needs no
// conversion from RGB and no copy, which was as much work as drawing it.
// On Windows the cache wants a DIB section (BitBlt is faster than pushing DIB
// bits), unless the page palettizes, in which case the 32-bit buffer is
// thrown away; a document's pages mostly go one way, so the last outcome
// picks the kind of buffer for the next page.
enum class RenderBuffer {
    Dib,
    Plain,
};

struct PageRenderTarget {
    Pixmap* pixmap = nullptr;
    fz_pixmap* fz = nullptr;
    RenderBuffer kind = RenderBuffer::Plain;
};

static bool NewRenderTarget(fz_context* ctx, fz_irect bounds, RenderBuffer kind, PageRenderTarget& t) {
    int w = bounds.x1 - bounds.x0;
    int h = bounds.y1 - bounds.y0;
    t.kind = kind;
#if OS_WIN
    if (kind == RenderBuffer::Dib) {
        t.pixmap = AllocPixmapDIB(w, h);
    } else {
        t.pixmap = AllocPixmap(w, h, PixmapFormat::BGRA8, false);
    }
#else
    t.pixmap = AllocPixmap(w, h, PixmapFormat::BGRA8, false);
#endif
    if (!t.pixmap) {
        return false;
    }
    // mupdf lays rows out at w * 4 bytes, like our BGRA8
    ReportIf(t.pixmap->stride != w * 4);
    fz_try(ctx) {
        t.fz = fz_new_pixmap_with_bbox_and_data(ctx, fz_device_bgr(ctx), bounds, nullptr, 1, t.pixmap->data);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        FreePixmap(t.pixmap);
        t.pixmap = nullptr;
        return false;
    }
    return true;
}

static void FreeRenderTarget(fz_context* ctx, PageRenderTarget& t) {
    fz_drop_pixmap(ctx, t.fz);
    t.fz = nullptr;
    FreePixmap(t.pixmap);
    t.pixmap = nullptr;
}

#if OS_WIN
// the same pixels in a DIB section, for a page that was expected to palettize
// and didn't
static Pixmap* PixmapToDib(Pixmap* p) {
    Pixmap* dib = AllocPixmapDIB(p->width, p->height);
    if (!dib) {
        return p;
    }
    CopyPixmapRows(dib, p->data, p->stride);
    FreePixmap(p);
    return dib;
}
#endif

// the rendered page for the cache: palettized when it has few enough colors
// (a quarter of the memory), otherwise the target itself. palettizedOut says
// which, for the next render's choice of buffer
static Pixmap* FinishRenderTarget(fz_context* ctx, PageRenderTarget& t, bool preserveAlpha, bool* palettizedOut) {
    Pixmap* res = t.pixmap;
    t.pixmap = nullptr;
    *palettizedOut = false;
#if OS_WIN
    if (!preserveAlpha) {
        RenderedBitmap* pal = TryRenderAsPaletteImage(t.fz, PixelOrder::Bgr);
        if (pal) {
            FreePixmap(res);
            res = PixmapFromRenderedBitmap(pal);
            *palettizedOut = true;
        }
    }
    if (!*palettizedOut && t.kind == RenderBuffer::Plain) {
        res = PixmapToDib(res);
    }
#endif
    fz_drop_pixmap(ctx, t.fz);
    t.fz = nullptr;
    return res;
}

#if !OS_WIN
// an image's pixmap as a Pixmap; page renders paint into a PageRenderTarget
static Pixmap* NewPixmapFromFzPixmap(fz_context* ctx, fz_pixmap* pixmap) {
    fz_pixmap* bgrPixmap = NewBgrPixmap(ctx, pixmap);
    if (!bgrPixmap) {
        return nullptr;
    }

    Pixmap* res = AllocPixmap(bgrPixmap->w, bgrPixmap->h, PixmapFormat::BGRA8, false);
    if (res) {
        res->xres = (float)bgrPixmap->xres;
        res->yres = (float)bgrPixmap->yres;
        u8* dst = res->data;
        u8* src = bgrPixmap->samples;
        size_t rowBytes = (size_t)bgrPixmap->w * 4;
        for (int y = 0; y < bgrPixmap->h; y++) {
            memcpy(dst, src, rowBytes);
            dst += res->stride;
            src += bgrPixmap->stride;
        }
    }
    fz_drop_pixmap(ctx, bgrPixmap);
    return res;
}
#endif

static TocItem* NewTocItemWithDestination(Arena* arena, TocItem* parent, Str title, IPageDestination* dest) {
    auto* res = AllocTocItem(arena, title, 0);
    res->parent = parent;
    res->dest = dest;
    return res;
}

// TODO: could be optimized
static bool RectFullyContains(RectF r1, RectF r2) {
    // if same size, we don't consider it that one covers another
    if (r1 == r2) {
        return false;
    }
    return r1.Contains(r2.TL()) && r1.Contains(r2.BR());
}

// if an elements fully obscures another, remove it from the list
static bool RemoveHeWhoFullyContains(Vec<IPageElement*>& els) {
    int n = len(els);
    ReportIf(n < 2);
    for (int i = 0; i < n; i++) {
        RectF r1 = els[i]->GetRect();
        for (int j = 0; j < n; j++) {
            if (j == i) {
                continue; // skip checking against self
            }
            auto r2 = els[j]->GetRect();
            if (RectFullyContains(r1, r2)) {
                VecRemoveAtFast(els, i);
                return true;
            }
        }
    }
    return false;
}

// if we have multiple elements at the same position, pick the one
// that is fully obscured by all other elements
// if not fully obscured, return the first one
static IPageElement* PickBestElement(Vec<IPageElement*>& els) {
    int n = len(els);
    if (n == 0) {
        return nullptr;
    }
    if (n == 1) {
        return els[0];
    }

    // for https://github.com/sumatrapdfreader/sumatrapdf/issues/5200
    // priority for destinations (e.g. links) over images
    for (IPageElement* el : els) {
        if (el->GetKind() == kindPageElementDest) {
            return el;
        }
    }
Encore:
    bool didRemove = RemoveHeWhoFullyContains(els);
    if (didRemove) {
        ReportIf(len(els) != n - 1);
        n = len(els);
        if (n == 1) {
            return els[0];
        }
        goto Encore;
    }
    return els[0];
}

// don't delete the result
NO_INLINE static IPageElement* FzGetElementAtPos(FzPageInfo* pageInfo, PointF pt) {
    if (!pageInfo) {
        return nullptr;
    }
    Vec<IPageElement*> res;

    for (auto* pel : pageInfo->links) {
        if (LinkContainsPoint(pel, pt)) {
            VecAppend(res, pel);
        }
    }

    for (auto* pel : pageInfo->autoLinks) {
        if (pel->GetRect().Contains(pt)) {
            VecAppend(res, pel);
        }
    }

    for (auto* pel : pageInfo->comments) {
        if (pel->GetRect().Contains(pt)) {
            VecAppend(res, pel);
        }
    }

    fz_point p = {pt.x, pt.y};
    for (auto& img : pageInfo->images) {
        fz_rect ir = img->rect;
        if (IsPointInRect(ir, p)) {
            VecAppend(res, img->imageElement);
        }
    }
    return PickBestElement(res);
}

static void BuildElementsInfo(FzPageInfo* pageInfo) {
    if (!pageInfo || !pageInfo->elementsNeedRebuilding) {
        return;
    }
    pageInfo->elementsNeedRebuilding = false;
    auto& els = pageInfo->allElements;

    int total = len(pageInfo->images) + len(pageInfo->links) + len(pageInfo->autoLinks) + len(pageInfo->comments);
    VecClear(els);
    VecReserve(els, total);

    // since all elements lists are in last-to-first order, append
    // item types in inverse order and reverse the whole list at the end
    for (auto& img : pageInfo->images) {
        VecAppend(els, img->imageElement);
    }
    for (auto& pel : pageInfo->links) {
        VecAppend(els, pel);
    }
    for (auto& pel : pageInfo->autoLinks) {
        VecAppend(els, pel);
    }
    for (auto& comment : pageInfo->comments) {
        VecAppend(els, comment);
    }
    VecReverse(els);
}

static void FzLinkifyPageText(FzPageInfo* pageInfo, fz_stext_page* stext) {
    if (!pageInfo || !stext) {
        return;
    }

    Rect* coords;
    Str pageTextUtf8 = FzTextPageToUtf8(stext, &coords);
    if (len(pageTextUtf8) == 0) {
        // even for empty text FzTextPageToUtf8 allocates coords via Vec::Take
        free(coords);
        str::Free(pageTextUtf8);
        return;
    }

    Utf8PageText pageText = MakeUtf8PageTextTemp(pageTextUtf8);
    LinkRectList* list = LinkifyText(pageText, coords);
    str::Free(pageTextUtf8);

    for (int i = 0; i < len(list->links); i++) {
        fz_rect bbox = list->coords[i];
        bool overlaps = false;
        for (auto* pel : pageInfo->links) {
            if (FzRectOverlap(bbox, pel->GetRect()) >= 0.25f) {
                overlaps = true;
                break;
            }
        }
        if (overlaps) {
            continue;
        }

        TempStr uri = list->links[i];
        if (len(uri) == 0) {
            continue;
        }

        // TODO: those leak on xps
        auto* dest = new PageDestinationURL(uri);
        auto* pel = new PageElementDestination(dest);
        pel->rect = ToRectF(bbox);
        VecAppend(pageInfo->autoLinks, pel);
    }
    delete list;
    free(coords);
}

// image blocks get the visible bbox (clip path and page), not the whole
// image: a cropped photo is drawn masked by a clip (#6441)
constexpr int kImageTextPageFlags = FZ_STEXT_PRESERVE_IMAGES | FZ_STEXT_CLIP;

// a block whose image is entirely clipped away isn't shown
static bool IsVisibleImageBlock(fz_stext_block* block) {
    if (block->type != FZ_STEXT_BLOCK_IMAGE || fz_is_empty_rect(block->bbox)) {
        return false;
    }
    // no colorspace = stencil mask painted with the fill color, not a
    // picture (#1480)
    return block->u.i.image->colorspace != nullptr;
}

static void FzFindImagePositions(fz_context* ctx, int pageNo, Location loc, Vec<FitzPageImageInfo*>& images,
                                 fz_stext_page* stext) {
    if (!stext) {
        return;
    }
    fz_stext_block* block = stext->first_block;
    while (block) {
        // FzFindImageAtIdx must skip the same blocks
        if (IsVisibleImageBlock(block)) {
            FitzPageImageInfo* img = new FitzPageImageInfo{block->bbox, block->u.i.transform};
            img->image = fz_keep_image(ctx, block->u.i.image);
            auto* pel = new PageElementImage();
            pel->pageNo = pageNo;
            pel->loc = loc;
            pel->rect = ToRectF(block->bbox);
            pel->imageID = len(images);
            img->imageElement = pel;
            VecAppend(images, img);
        }
        block = block->next;
    }
}

static fz_stext_page* FzLoadImageTextPage(fz_context* ctx, FzPageInfo* pageInfo) {
    fz_stext_options opts = NewTextPageOptions(kImageTextPageFlags);
    fz_stext_page* stext = nullptr;
    fz_var(stext);
    fz_try(ctx) {
        stext = fz_new_stext_page_from_page(ctx, pageInfo->page, &opts);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return stext;
}

// ctmOut, when given, receives the matrix the image is drawn with (unit
// square to page space, mupdf's flip already applied)
static fz_image* FzFindImageAtIdx(fz_context* ctx, FzPageInfo* pageInfo, int idx, fz_matrix* ctmOut = nullptr) {
    fz_stext_page* stext = FzLoadImageTextPage(ctx, pageInfo);
    if (!stext) {
        return nullptr;
    }
    // kind a hacky
    fz_stext_block* block = stext->first_block;
    while (block) {
        if (IsVisibleImageBlock(block)) {
            // Same skip as FzFindImagePositions, so imageID stays aligned.
            if (idx == 0) {
                fz_image* image = fz_keep_image(ctx, block->u.i.image);
                fz_matrix ctm = block->u.i.transform;
                // an svg around one raster: save and copy the raster itself
                fz_matrix inner = fz_identity;
                fz_image* raster = fz_unwrap_display_list_image(ctx, image, &inner);
                if (raster) {
                    fz_drop_image(ctx, image);
                    image = raster;
                    ctm = fz_concat(inner, ctm);
                }
                if (ctmOut) {
                    *ctmOut = ctm;
                }
                fz_drop_stext_page(ctx, stext);
                return image;
            }
            idx--;
        }
        block = block->next;
    }
    fz_drop_stext_page(ctx, stext);
    return nullptr;
}

// --- dark-mode image preservation helpers (ported from dengxibo/sumatrapdf-plus) ---

static void FzAppendPageImageRect(fz_context* ctx, Vec<FitzPageImageInfo*>& images, int pageNo, Location loc,
                                  fz_rect bbox, fz_image* image) {
    if (fz_is_empty_rect(bbox) || fz_is_infinite_rect(bbox)) {
        return;
    }
    RectF rf = ToRectF(bbox);
    if (rf.IsEmpty()) {
        return;
    }
    for (FitzPageImageInfo* existing : images) {
        if (FzRectOverlap(existing->rect, rf) > 0.85f) {
            if (ctx && image && !existing->image) {
                existing->image = fz_keep_image(ctx, image);
            }
            return;
        }
    }
    FitzPageImageInfo* img = new FitzPageImageInfo{bbox, fz_identity};
    if (ctx && image) {
        img->image = fz_keep_image(ctx, image);
    }
    auto* pel = new PageElementImage();
    pel->pageNo = pageNo;
    pel->loc = loc;
    pel->rect = rf;
    pel->imageID = len(images);
    img->imageElement = pel;
    VecAppend(images, img);
}

// A pass-through-free device that records the page rects of drawn images,
// including content-stream images that text extraction doesn't see. Tracks
// the clip stack so recorded rects are clipped to what's actually visible.
constexpr int kImgCollectStackSize = 96;

typedef struct {
    fz_device super;
    Vec<FitzPageImageInfo*>* images;
    int pageNo;
    Location loc;
    int top;
    fz_rect stack[kImgCollectStackSize];
} fz_image_collect_device;

static void fz_img_collect_add(fz_context* ctx, fz_device* dev, fz_rect rect, bool clip, fz_image* image) {
    fz_image_collect_device* d = (fz_image_collect_device*)dev;
    if (d->top > 0 && d->top <= kImgCollectStackSize) {
        rect = fz_intersect_rect(rect, d->stack[d->top - 1]);
    }
    if (!clip && !fz_is_empty_rect(rect)) {
        FzAppendPageImageRect(ctx, *d->images, d->pageNo, d->loc, rect, image);
    }
    if (clip && ++d->top <= kImgCollectStackSize) {
        d->stack[d->top - 1] = rect;
    }
}

static void fz_img_collect_fill_image(fz_context* ctx, fz_device* dev, fz_image* image, fz_matrix ctm, float /*alpha*/,
                                      fz_color_params /*colorParams*/) {
    fz_img_collect_add(ctx, dev, fz_transform_rect(fz_unit_rect, ctm), false, image);
}

// Image masks are knockouts / stencil shapes, not photos, so dark-mode preserve
// must not treat them as artwork (#5806). Ignoring them is the whole job: this
// used to call fz_img_collect_add() with clip=true, which pushed a clip that
// nothing ever pops - fill_image_mask is not a clipping operation and has no
// matching pop_clip, unlike clip_image_mask below. Every mask on a page then
// narrowed the rect of every image drawn after it (often below the preserve
// min size, so a full-page image stopped being preserved and got recolored)
// and left d->top too high for the rest of the page (#5887).
static void fz_img_collect_fill_image_mask(fz_context* /*ctx*/, fz_device* /*dev*/, fz_image* /*img*/,
                                           fz_matrix /*ctm*/, fz_colorspace* /*cs*/, const float* /*color*/,
                                           float /*alpha*/, fz_color_params /*colorParams*/) {}

static void fz_img_collect_clip_path(fz_context* ctx, fz_device* dev, const fz_path* path, int /*evenOdd*/,
                                     fz_matrix ctm, fz_rect /*scissor*/) {
    fz_img_collect_add(ctx, dev, fz_bound_path(ctx, path, nullptr, ctm), true, nullptr);
}

static void fz_img_collect_clip_stroke_path(fz_context* ctx, fz_device* dev, const fz_path* path,
                                            const fz_stroke_state* stroke, fz_matrix ctm, fz_rect /*scissor*/) {
    fz_img_collect_add(ctx, dev, fz_bound_path(ctx, path, stroke, ctm), true, nullptr);
}

static void fz_img_collect_clip_text(fz_context* ctx, fz_device* dev, const fz_text* text, fz_matrix ctm,
                                     fz_rect /*scissor*/) {
    fz_img_collect_add(ctx, dev, fz_bound_text(ctx, text, nullptr, ctm), true, nullptr);
}

static void fz_img_collect_clip_stroke_text(fz_context* ctx, fz_device* dev, const fz_text* text,
                                            const fz_stroke_state* stroke, fz_matrix ctm, fz_rect /*scissor*/) {
    fz_img_collect_add(ctx, dev, fz_bound_text(ctx, text, stroke, ctm), true, nullptr);
}

static void fz_img_collect_clip_image_mask(fz_context* ctx, fz_device* dev, fz_image* /*img*/, fz_matrix ctm,
                                           fz_rect /*scissor*/) {
    fz_img_collect_add(ctx, dev, fz_transform_rect(fz_unit_rect, ctm), true, nullptr);
}

static void fz_img_collect_pop_clip(fz_context* /*ctx*/, fz_device* dev) {
    fz_image_collect_device* d = (fz_image_collect_device*)dev;
    if (d->top > 0) {
        d->top--;
    }
}

static void fz_img_collect_begin_mask(fz_context* ctx, fz_device* dev, fz_rect rect, int /*luminosity*/,
                                      fz_colorspace* /*cs*/, const float* /*bc*/, fz_color_params /*colorParams*/) {
    fz_img_collect_add(ctx, dev, rect, true, nullptr);
}

static void fz_img_collect_end_mask(fz_context* ctx, fz_device* dev, fz_function* /*fn*/) {
    fz_img_collect_pop_clip(ctx, dev);
}

static void fz_img_collect_begin_group(fz_context* ctx, fz_device* dev, fz_rect rect, fz_colorspace* /*cs*/,
                                       int /*isolated*/, int /*knockout*/, int /*blendmode*/, float /*alpha*/) {
    fz_img_collect_add(ctx, dev, rect, true, nullptr);
}

static void fz_img_collect_end_group(fz_context* ctx, fz_device* dev) {
    fz_img_collect_pop_clip(ctx, dev);
}

static int fz_img_collect_begin_tile(fz_context* ctx, fz_device* dev, fz_rect area, fz_rect /*view*/, float /*xstep*/,
                                     float /*ystep*/, fz_matrix ctm, int /*id*/, int /*docId*/) {
    fz_img_collect_add(ctx, dev, fz_transform_rect(area, ctm), false, nullptr);
    return 0;
}

static void fz_img_collect_end_tile(fz_context* /*ctx*/, fz_device* /*dev*/) {}

static fz_device* FzNewImageCollectDevice(fz_context* ctx, Vec<FitzPageImageInfo*>* images, int pageNo, Location loc) {
    fz_image_collect_device* dev = fz_new_derived_device(ctx, fz_image_collect_device);
    dev->super.fill_image = fz_img_collect_fill_image;
    dev->super.fill_image_mask = fz_img_collect_fill_image_mask;
    dev->super.clip_path = fz_img_collect_clip_path;
    dev->super.clip_stroke_path = fz_img_collect_clip_stroke_path;
    dev->super.clip_text = fz_img_collect_clip_text;
    dev->super.clip_stroke_text = fz_img_collect_clip_stroke_text;
    dev->super.clip_image_mask = fz_img_collect_clip_image_mask;
    dev->super.pop_clip = fz_img_collect_pop_clip;
    dev->super.begin_mask = fz_img_collect_begin_mask;
    dev->super.end_mask = fz_img_collect_end_mask;
    dev->super.begin_group = fz_img_collect_begin_group;
    dev->super.end_group = fz_img_collect_end_group;
    dev->super.begin_tile = fz_img_collect_begin_tile;
    dev->super.end_tile = fz_img_collect_end_tile;
    dev->images = images;
    dev->pageNo = pageNo;
    dev->loc = loc;
    dev->top = 0;
    return &dev->super;
}

static void FzCollectImagesFromPageContent(fz_context* ctx, int pageNo, FzPageInfo* pageInfo, fz_page* page,
                                           fz_cookie* cookie) {
    fz_device* dev = nullptr;
    fz_var(dev);
    fz_try(ctx) {
        dev = FzNewImageCollectDevice(ctx, &pageInfo->images, pageNo, pageInfo->loc);
        fz_run_page(ctx, page, dev, fz_identity, cookie);
    }
    fz_always(ctx) {
        if (dev) {
            fz_drop_device(ctx, dev);
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
}

static fz_image* FzFindImageByRect(fz_context* ctx, FzPageInfo* pageInfo, fz_rect target) {
    fz_stext_page* stext = FzLoadImageTextPage(ctx, pageInfo);
    if (!stext) {
        return nullptr;
    }
    float bestOverlap = 0.f;
    fz_image* best = nullptr;
    fz_stext_block* block = stext->first_block;
    while (block) {
        if (block->type != FZ_STEXT_BLOCK_IMAGE) {
            block = block->next;
            continue;
        }
        fz_image* image = block->u.i.image;
        if (!image) {
            block = block->next;
            continue;
        }
        float overlap = FzRectOverlap(block->bbox, target);
        if (overlap > bestOverlap) {
            if (best) {
                fz_drop_image(ctx, best);
            }
            bestOverlap = overlap;
            best = fz_keep_image(ctx, image);
        }
        block = block->next;
    }
    fz_drop_stext_page(ctx, stext);
    if (bestOverlap < 0.45f) {
        if (best) {
            fz_drop_image(ctx, best);
            best = nullptr;
        }
    }
    return best;
}

static fz_image* FzGetKeptPageImage(fz_context* ctx, FzPageInfo* pageInfo, int idx) {
    if (!pageInfo || idx < 0 || idx >= len(pageInfo->images)) {
        return nullptr;
    }
    FitzPageImageInfo* info = pageInfo->images[idx];
    if (info->image) {
        return fz_keep_image(ctx, info->image);
    }
    return FzFindImageByRect(ctx, pageInfo, info->rect);
}

// --- end dark-mode image preservation helpers ---

static fz_link* FixupPageLinks(fz_link* root) {
    // Links in PDF documents are added from bottom-most to top-most,
    // i.e. links that appear later in the list should be preferred
    // to links appearing before. Since we search from the start of
    // the (single-linked) list, we have to reverse the order of links
    // (https://code.google.com/archive/p/sumatrapdf/issues/1303)
    fz_link* new_root = nullptr;
    while (root) {
        fz_link* tmp = root->next;
        root->next = new_root;
        new_root = root;
        root = tmp;

        // there are PDFs that have x,y positions in reverse order, so fix them up
        fz_link* link = new_root;
        if (link->rect.x0 > link->rect.x1) {
            std::swap(link->rect.x0, link->rect.x1);
        }
        if (link->rect.y0 > link->rect.y1) {
            std::swap(link->rect.y0, link->rect.y1);
        }
        ReportIf(link->rect.x1 < link->rect.x0);
        ReportIf(link->rect.y1 < link->rect.y0);
    }
    return new_root;
}

// mupdf's own conversion from a PDF action / destination object to a link uri
// (pdf-link.c). Not in a public header, so declare it here, like the other
// mupdf internals this file reaches into.
extern "C" char* pdf_parse_link_action(fz_context* ctx, pdf_document* doc, pdf_obj* action, int pagenum);
extern "C" char* pdf_parse_link_dest(fz_context* ctx, pdf_document* doc, pdf_obj* dest);

// mupdf only makes links out of /Link annotations (pdf_load_link() rejects
// every other subtype). A PDF can just as well navigate from a pushbutton form
// field: a /Widget annotation with a GoTo or URI action, which is how documents
// produced by Acrobat draw "back to where you came from" arrows. Those are
// followed by Acrobat and by browsers, and by SumatraPDF up to 3.1.2. Give them
// the same fz_links a /Link annotation gets, so they hover, click, and follow
// like any other link (fixes #1914).
static fz_link* MakePushButtonWidgetLinks(fz_context* ctx, pdf_document* doc, pdf_page* pdfpage, int pageNo) {
    fz_link* head = nullptr;
    fz_link* tail = nullptr;
    for (pdf_annot* w = pdf_first_widget(ctx, pdfpage); w; w = pdf_next_widget(ctx, w)) {
        char* uri = nullptr;
        fz_rect rect{};
        fz_var(uri);
        fz_var(rect);
        fz_try(ctx) {
            if (pdf_widget_type(ctx, w) == PDF_WIDGET_TYPE_BUTTON) {
                // same places pdf_load_link() looks, in the same order
                pdf_obj* obj = pdf_annot_obj(ctx, w);
                pdf_obj* dest = pdf_dict_get(ctx, obj, PDF_NAME(Dest));
                if (dest) {
                    uri = pdf_parse_link_dest(ctx, doc, dest);
                } else {
                    pdf_obj* action = pdf_dict_get(ctx, obj, PDF_NAME(A));
                    if (!action) {
                        action = pdf_dict_geta(ctx, pdf_dict_get(ctx, obj, PDF_NAME(AA)), PDF_NAME(U), PDF_NAME(D));
                    }
                    // returns null for actions that aren't navigation
                    // (JavaScript, ResetForm, ...), which stay non-links
                    uri = pdf_parse_link_action(ctx, doc, action, pageNo - 1);
                }
                if (uri) {
                    rect = pdf_bound_annot(ctx, w);
                }
            }
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            // pdf_bound_annot() can throw after uri was allocated.
            fz_free(ctx, uri);
            uri = nullptr;
        }
        if (!uri) {
            continue;
        }

        fz_link* link = nullptr;
        fz_try(ctx) {
            link = pdf_new_link(ctx, pdfpage, rect, uri, pdf_annot_obj(ctx, w));
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            link = nullptr;
        }
        fz_free(ctx, uri);
        if (!link) {
            continue;
        }
        if (!tail) {
            head = tail = link;
        } else {
            tail->next = link;
            tail = link;
        }
    }
    return head;
}

static char* LookupNamedJavaScript(fz_context* ctx, pdf_document* doc, Str name) {
    if (!ctx || !doc || len(name) == 0) {
        return nullptr;
    }
    pdf_obj* needle = nullptr;
    char* js = nullptr;
    fz_var(needle);
    fz_var(js);
    fz_try(ctx) {
        needle = pdf_new_string(ctx, name.s, (size_t)len(name));
        pdf_obj* found = pdf_lookup_name(ctx, doc, PDF_NAME(JavaScript), needle);
        if (found) {
            if (pdf_is_dict(ctx, found)) {
                found = pdf_dict_get(ctx, found, PDF_NAME(JS));
            }
            if (found) {
                js = pdf_load_stream_or_string_as_utf8(ctx, found);
            }
        }
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, needle);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        js = nullptr;
    }
    return js;
}

// true when a document-level script defines function `name` and shows a
// popUpMenu, so name([...]) calls pass it the menu items (KiCad, issue #6503)
static bool DocJsDefinesMenuFunction(fz_context* ctx, pdf_document* doc, Str name) {
    pdf_obj* tree = nullptr;
    bool found = false;
    fz_var(tree);
    fz_var(found);
    fz_try(ctx) {
        tree = pdf_load_name_tree(ctx, doc, PDF_NAME(JavaScript));
        int n = pdf_dict_len(ctx, tree);
        for (int i = 0; i < n && !found; i++) {
            pdf_obj* jsObj = pdf_dict_get_val(ctx, tree, i);
            if (pdf_is_dict(ctx, jsObj)) {
                jsObj = pdf_dict_get(ctx, jsObj, PDF_NAME(JS));
            }
            if (!jsObj) {
                continue;
            }
            char* js = pdf_load_stream_or_string_as_utf8(ctx, jsObj);
            found = JsDefinesMenuFunction(Str(js), name);
            fz_free(ctx, js);
        }
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, tree);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        found = false;
    }
    return found;
}

static int PageNoFromPdfDest(fz_context* ctx, pdf_document* doc, pdf_obj* dest);

// true when js is a script object's JavaScript holding Xpedition's string table
static bool XpStringsFromJsObj(fz_context* ctx, pdf_obj* jsObj, StrVec& strings) {
    if (pdf_is_dict(ctx, jsObj)) {
        jsObj = pdf_dict_get(ctx, jsObj, PDF_NAME(JS));
    }
    if (!jsObj) {
        return false;
    }
    char* js = pdf_load_stream_or_string_as_utf8(ctx, jsObj);
    bool ok = ParseXpeditionStrings(Str(js), strings);
    fz_free(ctx, js);
    if (!ok) {
        strings.Reset();
    }
    return ok;
}

// Xpedition's string table, from the catalog's /OpenAction script or a
// document-level one (issue #6517)
static void DocXpeditionStrings(fz_context* ctx, pdf_document* doc, StrVec& strings) {
    pdf_obj* tree = nullptr;
    fz_var(tree);
    fz_try(ctx) {
        pdf_obj* root = pdf_dict_get(ctx, pdf_trailer(ctx, doc), PDF_NAME(Root));
        pdf_obj* open = pdf_dict_gets(ctx, root, "OpenAction");
        bool found = false;
        if (pdf_name_eq(ctx, pdf_dict_get(ctx, open, PDF_NAME(S)), PDF_NAME(JavaScript))) {
            found = XpStringsFromJsObj(ctx, open, strings);
        }
        if (!found) {
            tree = pdf_load_name_tree(ctx, doc, PDF_NAME(JavaScript));
            int n = pdf_dict_len(ctx, tree);
            for (int i = 0; i < n && !found; i++) {
                found = XpStringsFromJsObj(ctx, pdf_dict_get_val(ctx, tree, i), strings);
            }
        }
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, tree);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        strings.Reset();
    }
}

// Xpedition jumps return named dest "[{n}]"; turn them into "#<0-based page>"
// that GetJsMenuAction understands, or nothing when the dest doesn't exist
static void ResolveXpNamedDests(fz_context* ctx, pdf_document* doc, PageDestinationJsMenu* menu) {
    StrVec resolved;
    for (int i = 0; i < len(menu->returns); i++) {
        Str ret = menu->returns[i];
        if (!str::StartsWith(ret, StrL("[{"))) {
            resolved.Append(ret);
            continue;
        }
        int pageNo = 0;
        pdf_obj* name = nullptr;
        fz_var(name);
        fz_try(ctx) {
            name = pdf_new_string(ctx, ret.s, (size_t)len(ret));
            pageNo = PageNoFromPdfDest(ctx, doc, name);
        }
        fz_always(ctx) {
            pdf_drop_obj(ctx, name);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            pageNo = 0;
        }
        resolved.Append(pageNo > 0 ? fmt("#%d", pageNo - 1) : TempStr{});
    }
    menu->returns = resolved;
}

// EPLAN schematics (discussion #3446): a cross-reference link is a /GoTo to the
// page with /Fit, and a /Next JavaScript action "highlight(page, [x0, y0, x1, y1]);"
// whose document-level function blinks a red box at the target in Acrobat (it adds
// a button field and toggles it with app.setInterval). Parse the call without
// running JS; page is 0-based, the rect in that page's PDF user space.
static bool ParseEplanHighlightCall(Str js, int* pageIdx, fz_rect* rect) {
    int start = str::IndexOf(js, StrL("highlight("));
    if (start < 0) {
        return false;
    }
    // a whole identifier, not e.g. "myhighlight("
    if (start > 0) {
        char prev = js.s[start - 1];
        if (str::IsAlNum(prev) || prev == '_' || prev == '$' || prev == '.') {
            return false;
        }
    }
    TempStr call = str::DupTemp(Str(js.s + start + 10, js.len - start - 10));
    char* s = call.s;
    char* end = nullptr;
    long page = strtol(s, &end, 10);
    if (end == s || page < 0) {
        return false;
    }
    s = end;
    auto expect = [&s](char c) {
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
            s++;
        }
        if (*s != c) {
            return false;
        }
        s++;
        return true;
    };
    if (!expect(',') || !expect('[')) {
        return false;
    }
    float v[4];
    for (int i = 0; i < 4; i++) {
        if (i > 0 && !expect(',')) {
            return false;
        }
        v[i] = strtof(s, &end);
        if (end == s) {
            return false;
        }
        s = end;
    }
    if (!expect(']') || !expect(')')) {
        return false;
    }
    *pageIdx = (int)page;
    *rect = fz_make_rect(std::min(v[0], v[2]), std::min(v[1], v[3]), std::max(v[0], v[2]), std::max(v[1], v[3]));
    return !fz_is_empty_rect(*rect);
}

// the document-level script defines EPLAN's highlight() (it draws with addField),
// so a highlight() call in a link isn't some other script's function
static bool DocJsDefinesEplanHighlight(fz_context* ctx, pdf_document* doc) {
    pdf_obj* tree = nullptr;
    bool found = false;
    fz_var(tree);
    fz_var(found);
    fz_try(ctx) {
        tree = pdf_load_name_tree(ctx, doc, PDF_NAME(JavaScript));
        int n = pdf_dict_len(ctx, tree);
        for (int i = 0; i < n && !found; i++) {
            pdf_obj* jsObj = pdf_dict_get_val(ctx, tree, i);
            if (pdf_is_dict(ctx, jsObj)) {
                jsObj = pdf_dict_get(ctx, jsObj, PDF_NAME(JS));
            }
            if (!jsObj) {
                continue;
            }
            char* js = pdf_load_stream_or_string_as_utf8(ctx, jsObj);
            Str s(js);
            found = str::Contains(s, StrL("function highlight")) && str::Contains(s, StrL("addField"));
            fz_free(ctx, js);
        }
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, tree);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        found = false;
    }
    return found;
}

// the first highlight() call in an action's /Next chain (a dict or an array)
static bool FindEplanHighlightInChain(fz_context* ctx, pdf_obj* action, int depth, int* pageIdx, fz_rect* rect) {
    // a malformed file can loop its /Next chain
    if (!action || depth > 8) {
        return false;
    }
    if (pdf_is_array(ctx, action)) {
        int n = pdf_array_len(ctx, action);
        for (int i = 0; i < n; i++) {
            if (FindEplanHighlightInChain(ctx, pdf_array_get(ctx, action, i), depth + 1, pageIdx, rect)) {
                return true;
            }
        }
        return false;
    }
    if (pdf_name_eq(ctx, pdf_dict_get(ctx, action, PDF_NAME(S)), PDF_NAME(JavaScript))) {
        pdf_obj* jsObj = pdf_dict_get(ctx, action, PDF_NAME(JS));
        if (jsObj) {
            char* js = pdf_load_stream_or_string_as_utf8(ctx, jsObj);
            bool ok = ParseEplanHighlightCall(Str(js), pageIdx, rect);
            fz_free(ctx, js);
            if (ok) {
                return true;
            }
        }
    }
    return FindEplanHighlightInChain(ctx, pdf_dict_get(ctx, action, PDF_NAME(Next)), depth + 1, pageIdx, rect);
}

// Altium schematic PDFs (and similar) put component metadata on /Link annots
// whose action is Acrobat JavaScript: either app.popUpMenu("...") inline, or a
// call to a named ShowCompProps_* function in catalog /Names /JavaScript.
// MuPDF does not turn JavaScript actions into fz_links (pdf_parse_link_action
// returns null), and pdf_first_annot skips /Link annots, so walk /Annots.
// Parse the menu strings without executing JS (issue #1198).
static void AppendJsMenuLinks(fz_context* ctx, pdf_document* doc, pdf_page* pdfpage, int pageNo,
                              Vec<PageElementDestination*>& links) {
    if (!ctx || !doc || !pdfpage) {
        return;
    }
    pdf_obj* annots = nullptr;
    int n = 0;
    fz_matrix ctm{};
    fz_try(ctx) {
        fz_rect mediabox;
        pdf_page_transform(ctx, pdfpage, &mediabox, &ctm);
        pdf_obj* pageObj = pdf_lookup_page_obj(ctx, doc, pageNo - 1);
        annots = pdf_dict_get(ctx, pageObj, PDF_NAME(Annots));
        n = pdf_array_len(ctx, annots);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return;
    }

    // the menu function last checked by DocJsDefinesMenuFunction, and its answer
    Str menuFnChecked;
    bool menuFnIsMenu = false;
    // Xpedition's string table, loaded for the first _c() link
    StrVec xpStrings;
    bool xpStringsLoaded = false;
    for (int i = 0; i < n; i++) {
        char* js = nullptr;
        fz_rect rect{};
        fz_var(js);
        fz_try(ctx) {
            pdf_obj* annot = pdf_array_get(ctx, annots, i);
            pdf_obj* subtype = pdf_dict_get(ctx, annot, PDF_NAME(Subtype));
            if (pdf_name_eq(ctx, subtype, PDF_NAME(Link))) {
                pdf_obj* action = pdf_dict_get(ctx, annot, PDF_NAME(A));
                pdf_obj* s = pdf_dict_get(ctx, action, PDF_NAME(S));
                if (pdf_name_eq(ctx, s, PDF_NAME(JavaScript))) {
                    pdf_obj* jsObj = pdf_dict_get(ctx, action, PDF_NAME(JS));
                    if (jsObj) {
                        js = pdf_load_stream_or_string_as_utf8(ctx, jsObj);
                        rect = pdf_dict_get_rect(ctx, annot, PDF_NAME(Rect));
                        rect = fz_transform_rect(rect, ctm);
                    }
                }
            }
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            js = nullptr;
        }
        if (!js) {
            continue;
        }
        StrVec items;
        StrVec returns;
        Vec<int> levels;
        ParseJsPopUpMenuItems(Str(js), items, levels);
        Str name = len(items) == 0 ? ExtractJsCallName(Str(js)) : Str{};
        if (name) {
            char* namedJs = LookupNamedJavaScript(ctx, doc, name);
            if (namedJs) {
                ParseJsPopUpMenuItems(Str(namedJs), items, levels);
                fz_free(ctx, namedJs);
            }
        }
        // Xpedition: the call's index arrays select strings from the document's table
        auto* dest = new PageDestinationJsMenu();
        if (str::Eq(name, StrL("_c")) && len(items) == 0) {
            if (!xpStringsLoaded) {
                xpStringsLoaded = true;
                DocXpeditionStrings(ctx, doc, xpStrings);
            }
            if (ParseXpeditionMenu(Str(js), xpStrings, dest)) {
                ResolveXpNamedDests(ctx, doc, dest);
                items = dest->items;
                returns = dest->returns;
            } else {
                VecReset(dest->levels);
            }
        }
        // KiCad: the items are the call's arguments, the function lives in any script
        if (name && len(items) == 0 && ParseJsMenuCallItems(Str(js), items, returns)) {
            if (!str::Eq(name, menuFnChecked)) {
                str::ReplaceWithCopy(&menuFnChecked, name);
                menuFnIsMenu = DocJsDefinesMenuFunction(ctx, doc, name);
            }
            if (!menuFnIsMenu) {
                items.Reset();
                returns.Reset();
            }
        }
        fz_free(ctx, js);
        if (len(items) == 0) {
            delete dest;
            continue;
        }
        dest->items = items;
        dest->returns = returns;
        if (len(levels) > 0) {
            dest->levels = levels;
        }
        dest->rect = ToRectF(rect);
        auto* pel = new PageElementDestination(dest);
        pel->pageNo = pageNo;
        pel->rect = dest->rect;
        VecAppend(links, pel);
    }
    str::Free(menuFnChecked);
}

// EPLAN: give each cross-reference link on the page the box its highlight() call
// would blink, so following the link marks it (see ParseEplanHighlightCall).
// *docChecked caches DocJsDefinesEplanHighlight per document (0: not yet, 1: yes, -1: no).
static void ApplyEplanHighlights(fz_context* ctx, pdf_document* doc, pdf_page* pdfpage, int pageNo,
                                 Vec<PageElementDestination*>& links, int* docChecked) {
    pdf_obj* annots = nullptr;
    int n = 0;
    fz_matrix ctm{};
    fz_try(ctx) {
        fz_rect mediabox;
        pdf_page_transform(ctx, pdfpage, &mediabox, &ctm);
        pdf_obj* pageObj = pdf_lookup_page_obj(ctx, doc, pageNo - 1);
        annots = pdf_dict_get(ctx, pageObj, PDF_NAME(Annots));
        n = pdf_array_len(ctx, annots);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return;
    }
    int nPages = pdf_count_pages(ctx, doc);
    for (int i = 0; i < n; i++) {
        int pageIdx = -1;
        fz_rect target{};
        fz_rect src{};
        bool found = false;
        fz_try(ctx) {
            pdf_obj* annot = pdf_array_get(ctx, annots, i);
            if (pdf_name_eq(ctx, pdf_dict_get(ctx, annot, PDF_NAME(Subtype)), PDF_NAME(Link))) {
                pdf_obj* action = pdf_dict_get(ctx, annot, PDF_NAME(A));
                // only a jump with the highlight chained after it, as EPLAN writes them
                bool isGoTo = pdf_name_eq(ctx, pdf_dict_get(ctx, action, PDF_NAME(S)), PDF_NAME(GoTo));
                if (isGoTo &&
                    FindEplanHighlightInChain(ctx, pdf_dict_get(ctx, action, PDF_NAME(Next)), 0, &pageIdx, &target)) {
                    src = fz_transform_rect(pdf_dict_get_rect(ctx, annot, PDF_NAME(Rect)), ctm);
                    found = pageIdx < nPages;
                }
            }
            if (found) {
                // the rect is in the target page's space, not this page's
                fz_rect mediabox;
                fz_matrix targetCtm;
                pdf_obj* targetObj = pdf_lookup_page_obj(ctx, doc, pageIdx);
                pdf_page_obj_transform(ctx, targetObj, &mediabox, &targetCtm);
                target = fz_transform_rect(target, targetCtm);
            }
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            found = false;
        }
        if (!found) {
            continue;
        }
        if (*docChecked == 0) {
            *docChecked = DocJsDefinesEplanHighlight(ctx, doc) ? 1 : -1;
        }
        if (*docChecked < 0) {
            return;
        }
        RectF srcRc = ToRectF(src);
        for (PageElementDestination* pel : links) {
            IPageDestination* d = pel->AsLink();
            if (!d || d->GetKind() != kindDestinationMupdf) {
                continue;
            }
            // the link's own box on this page; d->GetRect() is the destination
            RectF r = pel->rect;
            if (fabsf(r.x - srcRc.x) > 1.f || fabsf(r.y - srcRc.y) > 1.f || fabsf(r.dx - srcRc.dx) > 1.f ||
                fabsf(r.dy - srcRc.dy) > 1.f) {
                continue;
            }
            auto* md = (PageDestinationMupdf*)d;
            md->markPageNo = pageIdx + 1;
            md->markRect = ToRectF(target);
        }
    }
}

// Acrobat keeps /Info from an earlier trailer when an incremental update omits it (issue #1846).
static pdf_obj* PdfInfoFromTrailers(fz_context* ctx, pdf_document* doc) {
    if (!doc) {
        return nullptr;
    }
    pdf_obj* info = pdf_dict_get(ctx, pdf_trailer(ctx, doc), PDF_NAME(Info));
    if (info) {
        return info;
    }
    int n = doc->num_xref_sections;
    int start = doc->xref_base + 1;
    for (int i = start; i < n; i++) {
        pdf_obj* trailer = doc->xref_sections[i].trailer;
        if (!trailer) {
            continue;
        }
        info = pdf_dict_get(ctx, trailer, PDF_NAME(Info));
        if (info) {
            return info;
        }
    }
    return nullptr;
}

static pdf_obj* PdfCopyStrDict(fz_context* ctx, pdf_document* /*doc*/, pdf_obj* dict) {
    pdf_obj* copy = pdf_copy_dict(ctx, dict);
    for (int i = 0; i < pdf_dict_len(ctx, copy); i++) {
        pdf_obj* val = pdf_dict_get_val(ctx, copy, i);
        // resolve all indirect references
        if (pdf_is_indirect(ctx, val)) {
            auto* s = pdf_to_str_buf(ctx, val);
            auto slen = pdf_to_str_len(ctx, val);
            pdf_obj* val2 = pdf_new_string(ctx, s, slen);
            pdf_dict_put(ctx, copy, pdf_dict_get_key(ctx, copy, i), val2);
            pdf_drop_obj(ctx, val2);
        }
    }
    return copy;
}

static Str XmlLocalName(const char* tag) {
    if (!tag) {
        return {};
    }
    const char* colon = strrchr(tag, ':');
    if (colon) {
        return Str(colon + 1);
    }
    return Str(tag);
}

// local XMP name, then Info key; next pair starts after the Info key
static SeqStrings kXmpLocalMap =
    "title\0"
    "Title\0"
    "Title\0"
    "Title\0"
    "creator\0"
    "Author\0"
    "Author\0"
    "Author\0"
    "description\0"
    "Subject\0"
    "Subject\0"
    "Subject\0"
    "subject\0"
    "Keywords\0"
    "Keywords\0"
    "Keywords\0"
    "rights\0"
    "Copyright\0"
    "Copyright\0"
    "Copyright\0"
    "CreatorTool\0"
    "Creator\0"
    "Creator\0"
    "Creator\0"
    "Producer\0"
    "Producer\0"
    "CreateDate\0"
    "CreationDate\0"
    "CreationDate\0"
    "CreationDate\0"
    "ModifyDate\0"
    "ModDate\0"
    "ModDate\0"
    "ModDate\0";

static SeqStrings kXmpPrefixes = "dc\0pdf\0xmp\0xap\0";

enum class XmpValKind {
    Text,
    Date
};

static const struct {
    Str key;
    XmpValKind kind;
} kXmpFields[] = {
    {StrL("Title"), XmpValKind::Text},    {StrL("Author"), XmpValKind::Text},       {StrL("Subject"), XmpValKind::Text},
    {StrL("Keywords"), XmpValKind::Text}, {StrL("Copyright"), XmpValKind::Text},    {StrL("Creator"), XmpValKind::Text},
    {StrL("Producer"), XmpValKind::Text}, {StrL("CreationDate"), XmpValKind::Date}, {StrL("ModDate"), XmpValKind::Date},
};

static Str XmpInfoKey(Str local) {
    for (Str name = SeqStrFirst(kXmpLocalMap); len(name);) {
        Str info = SeqStrNext(name);
        if (str::Eq(name, local)) {
            return info;
        }
        name = SeqStrNext(info);
    }
    return {};
}

struct XmpFields {
    TempStr values[dimof(kXmpFields)];
};

static TempStr* XmpSlot(XmpFields* f, Str key) {
    for (int i = 0; i < dimof(kXmpFields); i++) {
        if (str::Eq(kXmpFields[i].key, key)) {
            return &f->values[i];
        }
    }
    return nullptr;
}

static void XmpSetIfEmpty(TempStr* slot, Str val) {
    if (!slot || len(*slot) > 0 || len(val) == 0) {
        return;
    }
    *slot = val;
}

static void XmlAppendText(fz_xml* n, str::Builder& b) {
    if (!n) {
        return;
    }
    const char* t = fz_xml_text(n);
    if (t) {
        b.Append(Str(t));
        return;
    }
    for (fz_xml* c = fz_xml_down(n); c; c = fz_xml_next(c)) {
        XmlAppendText(c, b);
    }
}

static TempStr XmlTrimTextTemp(Str raw) {
    if (len(raw) == 0) {
        return {};
    }
    TempStr s = str::DupTemp(raw);
    str::TrimWSInPlace(s, str::TrimOpt::Both);
    s.len -= str::NormalizeWSInPlace(s);
    return s;
}

static void XmlCollectLi(fz_xml* n, StrVec& vals, StrVec& langs) {
    if (!n || fz_xml_text(n)) {
        return;
    }
    if (str::Eq(XmlLocalName(fz_xml_tag(n)), StrL("li"))) {
        str::Builder b;
        XmlAppendText(n, b);
        TempStr s = XmlTrimTextTemp(ToStr(b));
        if (len(s) == 0) {
            return;
        }
        vals.Append(s);
        const char* lang = fz_xml_att(n, "xml:lang");
        langs.Append(lang ? Str(lang) : Str{});
        return;
    }
    for (fz_xml* c = fz_xml_down(n); c; c = fz_xml_next(c)) {
        XmlCollectLi(c, vals, langs);
    }
}

static TempStr XmlValueTemp(fz_xml* node) {
    StrVec vals;
    StrVec langs;
    XmlCollectLi(node, vals, langs);
    if (len(vals) > 0) {
        bool anyLang = false;
        for (int i = 0; i < len(langs); i++) {
            if (len(langs[i]) > 0) {
                anyLang = true;
                break;
            }
        }
        if (anyLang) {
            for (int i = 0; i < len(langs); i++) {
                if (str::EqI(langs[i], StrL("x-default"))) {
                    return str::DupTemp(vals[i]);
                }
            }
            return str::DupTemp(vals[0]);
        }
        return JoinTemp(&vals, StrL(", "));
    }
    str::Builder b;
    XmlAppendText(node, b);
    return XmlTrimTextTemp(ToStr(b));
}

static void XmpTakeAtts(fz_xml* n, XmpFields* f) {
    for (Str local = SeqStrFirst(kXmpLocalMap); len(local);) {
        Str info = SeqStrNext(local);
        const char* v = fz_xml_att(n, CStrTemp(local));
        if (!v) {
            for (Str pfx = SeqStrFirst(kXmpPrefixes); len(pfx); pfx = SeqStrNext(pfx)) {
                v = fz_xml_att(n, CStrTemp(fmt("%s:%s", pfx, local)));
                if (v) {
                    break;
                }
            }
        }
        if (v && v[0]) {
            XmpSetIfEmpty(XmpSlot(f, info), XmlTrimTextTemp(Str(v)));
        }
        local = SeqStrNext(info);
    }
}

static void XmlWalkXmp(fz_xml* n, XmpFields* f) {
    if (!n) {
        return;
    }
    // parsed XML's root is a document node, not an element
    if (!fz_xml_up(n)) {
        for (fz_xml* c = fz_xml_down(n); c; c = fz_xml_next(c)) {
            XmlWalkXmp(c, f);
        }
        return;
    }
    if (fz_xml_text(n)) {
        return;
    }
    XmpTakeAtts(n, f);
    Str key = XmpInfoKey(XmlLocalName(fz_xml_tag(n)));
    if (len(key) > 0) {
        XmpSetIfEmpty(XmpSlot(f, key), XmlValueTemp(n));
    }
    for (fz_xml* c = fz_xml_down(n); c; c = fz_xml_next(c)) {
        XmlWalkXmp(c, f);
    }
}

// XMP dates are ISO-8601; Document Properties parses Info dates as PDF D:YYYYMMDD...
static TempStr XmpDateToPdfTemp(Str iso) {
    if (len(iso) < 4) {
        return {};
    }
    int y = 0;
    int m = 1;
    int d = 1;
    int h = 0;
    int mi = 0;
    int s = 0;
    Str rest = str::Parse(iso, "%4d-%2d-%2d", &y, &m, &d);
    if (!rest.s) {
        return {};
    }
    // e.g. Visagesoft's 10000-01-01
    if (y < 1900 || y > 2200) {
        return {};
    }
    if (len(rest) > 0 && rest.s[0] == 'T') {
        Str t = str::Parse(rest, "T%2d:%2d:%2d", &h, &mi, &s);
        if (t.s) {
            rest = t;
        }
        if (len(rest) > 0 && rest.s[0] == '.') {
            int i = 1;
            while (i < len(rest) && rest.s[i] >= '0' && rest.s[i] <= '9') {
                i++;
            }
            rest = Str(rest.s + i, rest.len - i);
        }
    }
    char tzSign = 0;
    int tzH = 0;
    int tzM = 0;
    if (len(rest) > 0 && rest.s[0] == 'Z') {
        tzSign = 'Z';
    } else if (len(rest) > 0 && (rest.s[0] == '+' || rest.s[0] == '-')) {
        tzSign = rest.s[0];
        str::Parse(Str(rest.s + 1, rest.len - 1), "%2d:%2d", &tzH, &tzM);
    }
    if (tzSign == 'Z') {
        return fmt("D:%04d%02d%02d%02d%02d%02dZ", y, m, d, h, mi, s);
    }
    if (tzSign == '+' || tzSign == '-') {
        return fmt("D:%04d%02d%02d%02d%02d%02d%c%02d'%02d'", y, m, d, h, mi, s, tzSign, tzH, tzM);
    }
    return fmt("D:%04d%02d%02d%02d%02d%02d", y, m, d, h, mi, s);
}

static bool PdfInfoHasValue(fz_context* ctx, pdf_obj* info, Str key) {
    pdf_obj* obj = pdf_dict_gets(ctx, info, CStrTemp(key));
    if (!obj) {
        return false;
    }
    const char* s = pdf_to_text_string(ctx, obj);
    return s && s[0];
}

static void PdfInfoPutMissing(fz_context* ctx, pdf_obj* info, Str key, Str val, XmpValKind kind) {
    if (len(val) == 0 || PdfInfoHasValue(ctx, info, key)) {
        return;
    }
    TempStr stored = val;
    if (kind == XmpValKind::Date) {
        stored = XmpDateToPdfTemp(val);
        if (len(stored) == 0) {
            return;
        }
    }
    pdf_dict_puts_drop(ctx, info, CStrTemp(key), pdf_new_text_string(ctx, CStrTemp(stored)));
}

// Fill Info keys the trailer dict omitted from Catalog /Metadata (XMP).
static void PdfFillInfoFromXmp(fz_context* ctx, pdf_document* doc, pdf_obj* info) {
    if (!doc || !info) {
        return;
    }
    pdf_obj* root = pdf_dict_get(ctx, pdf_trailer(ctx, doc), PDF_NAME(Root));
    pdf_obj* meta = pdf_dict_get(ctx, root, PDF_NAME(Metadata));
    if (!meta) {
        return;
    }

    fz_buffer* buf = nullptr;
    fz_xml* xml = nullptr;
    fz_var(buf);
    fz_var(xml);
    fz_try(ctx) {
        buf = pdf_load_stream(ctx, meta);
        xml = fz_parse_xml(ctx, buf, 0);
        XmpFields fields{};
        XmlWalkXmp(xml, &fields);
        for (int i = 0; i < dimof(kXmpFields); i++) {
            const auto& field = kXmpFields[i];
            PdfInfoPutMissing(ctx, info, field.key, fields.values[i], field.kind);
        }
    }
    fz_always(ctx) {
        fz_drop_xml(ctx, xml);
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        fz_warn(ctx, "Couldn't load XMP metadata");
    }
}

// Note: make sure to only call with docLock
// PdfLoadAttachment && PdfLoadAttachments must traverse in the same order
static Str PdfLoadAttachment(fz_context* ctx, pdf_document* doc, int no) {
    pdf_obj* dict = nullptr;
    fz_var(dict);
    Str res;

    fz_try(ctx) {
        dict = pdf_load_name_tree(ctx, doc, PDF_NAME(EmbeddedFiles));
        if (!dict) {
            break;
        }

        int n = pdf_dict_len(ctx, dict);
        for (int i = 0; i < n; i++) {
            pdf_obj* fs = pdf_dict_get_val(ctx, dict, i);
            if (no == i + 1) {
                fz_buffer* buf = pdf_load_embedded_file_contents(ctx, fs);
                if (buf && buf->len <= INT_MAX) {
                    res = str::Dup(Str((char*)buf->data, (int)buf->len));
                }
                fz_drop_buffer(ctx, buf);
                break;
            }
        }
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, dict);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        logf("PdfLoadAttachment() failed\n");
    }
    return res;
}

// load embedded file data from a file attachment annotation by PDF object number
static Str PdfLoadAnnotationAttachment(fz_context* ctx, pdf_document* doc, int objNum) {
    Str res;
    fz_try(ctx) {
        pdf_obj* obj = pdf_new_indirect(ctx, doc, objNum, 0);
        pdf_obj* fs = pdf_dict_get(ctx, obj, PDF_NAME(FS));
        if (!fs) {
            pdf_drop_obj(ctx, obj);
            break;
        }
        fz_buffer* buf = pdf_load_embedded_file_contents(ctx, fs);
        if (buf && buf->len <= INT_MAX) {
            res = str::Dup(Str((char*)buf->data, (int)buf->len));
        }
        fz_drop_buffer(ctx, buf);
        pdf_drop_obj(ctx, obj);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        logf("PdfLoadAnnotationAttachment(objNum=%d) failed\n", objNum);
    }
    return res;
}

// Note: make sure to only call with docLock
static fz_outline* PdfLoadAttachments(fz_context* ctx, pdf_document* doc, Str path) {
    fz_outline root{};
    pdf_obj* dict = nullptr;

    fz_var(root);
    fz_var(dict);

    fz_try(ctx) {
        dict = pdf_load_name_tree(ctx, doc, PDF_NAME(EmbeddedFiles));
        if (!dict) {
            break;
        }

        fz_outline* curr = &root;
        for (int i = 0; i < pdf_dict_len(ctx, dict); i++) {
            pdf_obj* fs = pdf_dict_get_val(ctx, dict, i);
            pdf_filespec_params fileParams = {};
            pdf_get_filespec_params(ctx, fs, &fileParams);
            const char* nameStr = fileParams.filename;
            if (len(nameStr) == 0 || (fileParams.size < 0)) {
                continue;
            }
            fz_outline* link = fz_new_outline(ctx);
            link->title = fz_strdup(ctx, nameStr);
            link->page.page = i + 1;
            link->uri = fz_strdup(ctx, nameStr);
            curr->next = link;
            curr = link;
        }
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, dict);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        logf("PdfLoadAttachments() failed for '%s'\n", path);
    }
    return root.next;
}

struct PageLabelInfo {
    int startAt = 0;
    int countFrom = 0;
    Str type;
    pdf_obj* prefix = nullptr;
};

static int CmpPageLabelInfo(const PageLabelInfo* a, const PageLabelInfo* b) {
    return a->startAt - b->startAt;
}

// Some PDFs (often scanned ebooks) assign a separate PageLabels entry to
// almost every page with only a custom prefix and no numbering style (/S).
// These aren't meaningful page numbers and break the toolbar display.
static bool IsPerPagePrefixOnlyLabels(Vec<PageLabelInfo>& data, int pageCount) {
    int n = len(data);
    if (n < 16 || pageCount <= 0 || n < pageCount / 4) {
        return false;
    }
    int prefixOnly = 0;
    for (int i = 0; i < n; i++) {
        PageLabelInfo& pli = data[i];
        if (len(pli.type) == 0 && pli.prefix) {
            prefixOnly++;
        }
    }
    return prefixOnly * 4 >= n * 3;
}

// Scanned ebooks converted from .pdg image collections leak internal image
// file names into PageLabels; treat those as no labels at all.
static bool PageLabelsContainInternalPdgNames(StrVec* labels, int pageCount) {
    int n = labels->size;
    int samples = std::min(n, pageCount);
    samples = std::min(samples, 32);
    for (int i = 0; i < samples; i++) {
        Str label = labels->At(i);
        if (str::ContainsI(label, StrL(".pdg"))) {
            return true;
        }
    }
    return false;
}

static TempStr FormatPageLabelTemp(Str type, int pageNo, Str prefix) {
    if (str::Eq(type, StrL("D"))) {
        return fmt("%s%d", prefix, pageNo);
    }
    if (str::EqI(type, StrL("R"))) {
        // roman numbering style
        TempStr number = str::FormatRomanNumeralTemp(pageNo);
        if (len(type) > 0 && type.s[0] == 'r') {
            str::ToLowerInPlace(number);
        }
        return fmt("%s%s", prefix, number);
    }
    if (str::EqI(type, StrL("A"))) {
        // alphabetic numbering style (A..Z, AA..ZZ, AAA..ZZZ, ...)
        str::Builder number;
        number.AppendChar((char)('A' + ((pageNo - 1) % 26)));
        for (int i = 0; i < (pageNo - 1) / 26; i++) {
            number.AppendChar(number[0]);
        }
        if (len(type) > 0 && type.s[0] == 'a') {
            str::ToLowerInPlace(ToStr(number));
        }
        return fmt("%s%s", prefix, ToStr(number));
    }
    return str::DupTemp(prefix);
}

static void BuildPageLabelRec(fz_context* ctx, pdf_obj* node, int pageCount, Vec<PageLabelInfo>& data, int depth) {
    if (depth >= 64) {
        return;
    }
    pdf_obj* obj = pdf_dict_gets(ctx, node, "Kids");
    if (obj != nullptr && !pdf_mark_obj(ctx, node)) {
        int n = pdf_array_len(ctx, obj);
        for (int i = 0; i < n; i++) {
            auto* arr = pdf_array_get(ctx, obj, i);
            BuildPageLabelRec(ctx, arr, pageCount, data, depth + 1);
        }
        pdf_unmark_obj(ctx, node);
        return;
    }
    obj = pdf_dict_gets(ctx, node, "Nums");
    if (obj == nullptr) {
        return;
    }
    int n = pdf_array_len(ctx, obj);
    for (int i = 0; i < n; i += 2) {
        pdf_obj* info = pdf_array_get(ctx, obj, i + 1);
        PageLabelInfo pli;
        // the key is attacker-controlled: INT_MAX + 1 in int is signed
        // overflow, undefined behavior (issue #5952)
        i64 startAt = (i64)pdf_to_int(ctx, pdf_array_get(ctx, obj, i)) + 1;
        if (startAt < 1 || startAt > (i64)pageCount) {
            continue;
        }
        pli.startAt = (int)startAt;

        pli.type = Str(pdf_to_name(ctx, pdf_dict_gets(ctx, info, "S")));
        pli.prefix = pdf_dict_gets(ctx, info, "P");
        pli.countFrom = pdf_to_int(ctx, pdf_dict_gets(ctx, info, "St"));
        // BuildPageLabelVec computes countFrom + j for j < pageCount: keep the
        // sum representable for an attacker-controlled /St near INT_MAX
        pli.countFrom = limitValue(pli.countFrom, 1, INT_MAX - pageCount);
        VecAppend(data, pli);
    }
}

static StrVec* BuildPageLabelVec(Arena* arena, fz_context* ctx, pdf_obj* root, int pageCount, bool includeCustom) {
    Vec<PageLabelInfo> data;
    BuildPageLabelRec(ctx, root, pageCount, data, 0);
    VecSort(data, CmpPageLabelInfo);

    int n = len(data);
    if (n == 0) {
        return nullptr;
    }

    PageLabelInfo& pli = data[0];
    if (n == 1 && pli.startAt == 1 && pli.countFrom == 1 && !pli.prefix && str::Eq(pli.type, StrL("D"))) {
        // this is the default case, no need for special treatment
        return nullptr;
    }
    if (!includeCustom && IsPerPagePrefixOnlyLabels(data, pageCount)) {
        return nullptr;
    }

    StrVec* labels = New<StrVec>(arena);
    for (int i = 0; i < pageCount; i++) {
        labels->Append(StrL(""));
    }

    for (int i = 0; i < n; i++) {
        pli = data[i];
        if (pli.startAt > pageCount) {
            break;
        }
        int secLen = pageCount + 1 - pli.startAt;
        if (i < n - 1 && data[i + 1].startAt <= pageCount) {
            secLen = data[i + 1].startAt - pli.startAt;
        }
        TempStr prefix = PdfToUtf8Temp(ctx, data[i].prefix);
        for (int j = 0; j < secLen; j++) {
            int idx = pli.startAt + j - 1;
            TempStr label = FormatPageLabelTemp(pli.type, pli.countFrom + j, prefix);
            labels->SetAt(idx, label);
        }
    }

    for (int idx = 0; (idx = labels->Find(Str(), idx)) != -1; idx++) {
        labels->SetAt(idx, StrL(""));
    }

    if (PageLabelsContainInternalPdgNames(labels, pageCount)) {
        labels->~StrVec();
        return nullptr;
    }
    return labels;
}
struct PageTreeStackItem {
    pdf_obj* kids = nullptr;
    int i = -1;
    int len = 0;
    int next_page_no = 0;

    PageTreeStackItem() = default;

    explicit PageTreeStackItem(fz_context* ctx, pdf_obj* kids, int next_page_no = 0) {
        this->kids = kids;
        this->len = pdf_array_len(ctx, kids);
        this->next_page_no = next_page_no;
    }
};

static void fz_lock_context_cs(void* user, int lock) {
    EngineMupdf* e = (EngineMupdf*)user;
    e->fz_locks[lock].Lock();
}

static void fz_unlock_context_cs(void* user, int lock) {
    EngineMupdf* e = (EngineMupdf*)user;
    e->fz_locks[lock].Unlock();
}

static void fz_print_cb(void* user, const char* msg) {
    Str msgStr = Str(msg);
    static AtomicBool seenMsg = 0;
    if (str::Contains(msgStr, StrL("generic error: couldn't find system font"))) {
        // this floods the log in some files
        // it shows a font name like this:
        // generic error: couldn't find system font 'AngsanaUPC-Bold'
        // generic error: couldn't find system font 'AngsanaUPC'
        // we only show the first missed font. Could use StrVec() to log every
        // missing font
        if (AtomicBoolGet(&seenMsg)) {
            return;
        }
        AtomicBoolSet(&seenMsg, true);
    }
    if (!str::EndsWith(msgStr, StrL("\n"))) {
        msgStr = str::JoinTemp(msgStr, StrL("\n"));
    }
    log(msgStr);
    EngineMupdf* engine = (EngineMupdf*)user;
    if (!engine) {
        return;
    }
    // logged above, not shown as "Errors in document": epub 3.0 is rendered
    // fine, a missing system font falls back to a default (issue #6027),
    // Movie (etc.) appearance streams are a MuPDF limitation, not a PDF defect,
    // hyphen tables are compiled out (issue #6109), and iText's closepath
    // with nothing to close draws nothing in any viewer (issue #6558)
    if (str::Contains(msgStr, StrL("unknown epub version")) ||
        str::Contains(msgStr, StrL("closepath with no current point")) ||
        str::Contains(msgStr, StrL("couldn't find system font")) ||
        str::Contains(msgStr, StrL("cannot create appearance stream")) ||
        str::Contains(msgStr, StrL("no hyphenation table"))) {
        return;
    }
    engine->AppendError(msgStr);
}

static void FzDbgWrite(fz_context*, void*, const void* data, size_t n) {
    log(Str((const char*)data, (int)n));
}

// unbuffered and stateless, so every context can share it
static fz_output gFzDbgOut = {nullptr, FzDbgWrite};

static void InstallFitzErrorCallbacks(EngineMupdf* engine, fz_context* ctx) {
    fz_set_warning_callback(ctx, fz_print_cb, (void*)engine);
    fz_set_error_callback(ctx, fz_print_cb, (void*)engine);
    // mupdf's debug output (form JavaScript errors, console.println) defaults
    // to stderr, which a GUI app doesn't have: the failed write throws
    fz_set_stddbg(ctx, &gFzDbgOut);
}

struct ContextThreadID {
    EngineMupdf* engine = nullptr;
    fz_context* ctx = nullptr;
    ThreadId threadID = 0;
};

static Vec<ContextThreadID> gPerThreadContexts;
static Mutex gPerThreadContextsCs;
static AtomicInt gEngineCount = 0;

static void InitializeEngineMupdf() {
    AtomicIntInc(&gEngineCount);
}

static void DeInitializeEngineMupdf() {
    auto n = AtomicIntDec(&gEngineCount);
    if (n > 0) return;
    ReportIf(n < 0);
    ScopedMutex cs(&gPerThreadContextsCs);
    VecReset(gPerThreadContexts);
}

// Shutdown waits for this to hit zero before freeing the system-font cache.
// FreeType faces alias those bytes until ~EngineMupdf drops the document.
int EngineMupdfCount() {
    return AtomicIntGet(&gEngineCount);
}

static fz_context* GetOrClonePerThreadContext(EngineMupdf* engine, fz_context* ctx) {
    ThreadId threadID = GetCurrentThreadId();
    {
        ScopedMutex cs(&gPerThreadContextsCs);
        for (auto& el : gPerThreadContexts) {
            if (el.engine == engine && el.threadID == threadID) {
                return el.ctx;
            }
        }
    }
    // clone context without holding gPerThreadContextsCs to avoid deadlock
    // with threads that hold fz_locks (e.g. docLock) and then call Ctx()
    // safe because only current thread can create a context for its own threadID
    auto* newCtx = fz_clone_context(ctx);
    if (!newCtx) {
        // OOM or unexpected clone failure: fall back to the engine's main context
        // rather than caching/returning nullptr (which would crash mupdf callers).
        return ctx;
    }
    {
        ScopedMutex cs(&gPerThreadContextsCs);
        ContextThreadID el{engine, newCtx, threadID};
        VecAppend(gPerThreadContexts, el);
    }
    return newCtx;
}

static void ReleasePerThreadContext(EngineMupdf* engine) {
    ThreadId threadID = GetCurrentThreadId();
    fz_context* ctxToDrop = nullptr;
    {
        ScopedMutex cs(&gPerThreadContextsCs);
        auto n = len(gPerThreadContexts);
        for (int i = 0; i < n; i++) {
            auto& el = gPerThreadContexts[i];
            if (el.engine == engine && el.threadID == threadID) {
                ctxToDrop = el.ctx;
                VecRemoveAtFast(gPerThreadContexts, i);
                break;
            }
        }
    }
    if (ctxToDrop) {
        fz_drop_context(ctxToDrop);
    }
}

// Release all per-thread contexts for a given engine (called from destructor)
static void ReleaseAllPerThreadContexts(EngineMupdf* engine) {
    Vec<fz_context*> ctxsToDrop;
    {
        ScopedMutex cs(&gPerThreadContextsCs);
        for (int i = len(gPerThreadContexts) - 1; i >= 0; i--) {
            auto& el = gPerThreadContexts[i];
            if (el.engine == engine) {
                VecAppend(ctxsToDrop, el.ctx);
                VecRemoveAtFast(gPerThreadContexts, i);
            }
        }
    }
    for (auto* ctx : ctxsToDrop) {
        fz_drop_context(ctx);
    }
}

EngineMupdf::EngineMupdf() {
    InitializeEngineMupdf();
    kind = kindEngineMupdf;
    defaultExt = str::Dup(StrL(".pdf"));
    fileDPI = 72.0f;

    fz_locks_ctx.user = this;
    fz_locks_ctx.lock = fz_lock_context_cs;
    fz_locks_ctx.unlock = fz_unlock_context_cs;
    _ctx = fz_new_context(nullptr, &fz_locks_ctx, FZ_STORE_DEFAULT);
    if (!_ctx) {
        // can happen when out of memory. Load() will fail
        log(StrL("EngineMupdf: fz_new_context() failed\n"));
        return;
    }
    InstallFitzErrorCallbacks(this, _ctx);

#if OS_WIN
    install_load_windows_font_funcs(_ctx);
#elif OS_LINUX
    install_load_linux_font_funcs(_ctx);
#elif OS_DARWIN
    install_load_mac_font_funcs(_ctx);
#endif
    InstallEmbeddedFontLoader();
    fz_register_document_handlers(_ctx);
    fz_register_ofd_handler(_ctx);
}

fz_context* EngineMupdf::Ctx() const {
    if (!_ctx) {
        // fz_new_context() failed in the constructor, likely OOM
        return nullptr;
    }
    return GetOrClonePerThreadContext(const_cast<EngineMupdf*>(this), _ctx);
}

// Frees what a page holds and leaves it empty but valid
static void FreePageInfo(fz_context* ctx, FzPageInfo* pi) {
    DeleteVecMembers(pi->links);
    DeleteVecMembers(pi->autoLinks);
    DeleteVecMembers(pi->comments);
    for (FitzPageImageInfo* img : pi->images) {
        if (img && img->image) {
            fz_drop_image(ctx, img->image);
            img->image = nullptr;
        }
    }
    DeleteVecMembers(pi->images);
    DeleteVecMembers(pi->annotations);
    DeleteVecMembers(pi->widgets);
    if (pi->retainedLinks) {
        fz_drop_link(ctx, pi->retainedLinks);
        pi->retainedLinks = nullptr;
    }
    if (pi->displayList) {
        fz_drop_display_list(ctx, pi->displayList);
        pi->displayList = nullptr;
    }
    pi->ResetDarkMode();
    if (pi->page) {
        fz_drop_page(ctx, pi->page);
        pi->page = nullptr;
    }
    // free the buffers, not just the elements: a dropped page is never destroyed
    VecReset(pi->links);
    VecReset(pi->autoLinks);
    VecReset(pi->comments);
    VecReset(pi->images);
    VecReset(pi->annotations);
    VecReset(pi->widgets);
    VecReset(pi->allElements);
    VecReset(pi->darkLegacySkipDevAbs);
    pi->annotsLoaded = false;
    pi->fullyLoaded = false;
    pi->elementsNeedRebuilding = true;
}

EngineMupdf::~EngineMupdf() {
    FreeProps(epubSidecarProps);
    str::Free(layerStatesAtLoad);
    str::Free(layerStates);
    pagesLock.Lock();

    auto* ctx = _ctx;
    for (Vec<FzPageInfo*>* v : chapterPages) {
        if (!v) {
            continue;
        }
        for (FzPageInfo* pi : *v) {
            FreePageInfo(ctx, pi);
            // storage is arena-owned: destroy in place, the arena frees it
            pi->~FzPageInfo();
        }
        v->~Vec<FzPageInfo*>();
    }
    // their pages were moved to the current table or destroyed
    for (Vec<FzPageInfo*>* v : retiredPages) {
        v->~Vec<FzPageInfo*>();
    }

    fz_drop_outline(ctx, outline);
    fz_drop_outline(ctx, attachments);

    if (pdfInfo) {
        pdf_drop_obj(ctx, pdfInfo);
    }

    if (pdfdoc) {
        pdf_drop_page_tree(ctx, pdfdoc);
    }

    fz_drop_document(ctx, _doc);
    fz_drop_buffer(ctx, fileBytes);
    // Drop per-thread clones only after the document (and any JS tied to _ctx) is gone.
    ReleaseAllPerThreadContexts(this);
    if (ctx) {
        fz_purge_glyph_cache(ctx);
    }
    fz_drop_context(ctx);

    if (pageLabels) {
        pageLabels->~StrVec();
        pageLabels = nullptr;
    }
    FreeTocItemRec(arena, pendingHeadingToc);
    pendingHeadingToc = nullptr;
    DestroyTocTree(tocTree);
    tocTree = nullptr;

    pagesLock.Unlock();

    DeInitializeEngineMupdf();
}

// caller holds (or doesn't need) pagesLock; RecursiveMutex makes re-entry safe
FzPageInfo* EngineMupdf::PageInfoByLoc(Location loc) {
    ScopedRecursiveMutex scope(&pagesLock);
    if (loc.chapter < 1 || loc.chapter > len(chapterPages)) {
        return nullptr;
    }
    Vec<FzPageInfo*>* v = chapterPages[loc.chapter - 1];
    if (!v || loc.page < 1 || loc.page > len(*v)) {
        return nullptr;
    }
    return (*v)[loc.page - 1];
}

FzPageInfo* EngineMupdf::PageInfoByPageNo(int pageNo) {
    return PageInfoByLoc(LocationFromPageNo(pageNo));
}

// runs fn on every FzPageInfo across every chapter, laid out or not
template <typename Fn>
static void ForEachPageInfo(EngineMupdf* e, const Fn& fn) {
    for (Vec<FzPageInfo*>* v : e->chapterPages) {
        if (!v) {
            continue;
        }
        for (FzPageInfo* pi : *v) {
            fn(pi);
        }
    }
}

//--- layers (optional content groups)

static void RequireLock(const ScopedRecursiveMutex& scope, const RecursiveMutex* lock) {
    if (ReportIf(!scope.Guards(lock))) {
        CrashMe();
    }
}

// "1" / "0" per optional content group.
static TempStr LayerStatesTemp(EngineMupdf* e, const ScopedRecursiveMutex& scope) {
    RequireLock(scope, &e->docLock);
    int n = e->layerCount;
    if (n <= 0) {
        return {};
    }
    char* s = (char*)AllocTemp(n + 1);
    auto* ctx = e->Ctx();
    fz_try(ctx) {
        for (int i = 0; i < n; i++) {
            s[i] = pdf_layer_is_enabled(ctx, e->pdfdoc, i) ? '1' : '0';
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return {};
    }
    s[n] = 0;
    return Str(s, n);
}

// remembers the document's own layer state, to save only what the user changed.
static void LoadLayerDefaults(EngineMupdf* e, const ScopedRecursiveMutex& scope) {
    RequireLock(scope, &e->docLock);
    auto* ctx = e->Ctx();
    fz_try(ctx) {
        e->layerCount = pdf_count_layers(ctx, e->pdfdoc);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        e->layerCount = 0;
    }
    str::ReplaceWithCopy(&e->layerStatesAtLoad, LayerStatesTemp(e, scope));
    str::ReplaceWithCopy(&e->layerStates, e->layerStatesAtLoad);
}

// The next render runs pages again with the new layer state: the cached
// display lists have the old one baked in
static void DropDisplayListsForLayers(EngineMupdf* e) {
    auto* ctx = e->Ctx();
    ForEachPageInfo(e, [ctx](FzPageInfo* pi) {
        if (pi->displayList) {
            fz_drop_display_list(ctx, pi->displayList);
            pi->displayList = nullptr;
        }
        pi->ResetDarkMode();
    });
}

class PasswordCloner : public PasswordUI {
    u8* cryptKey = nullptr;

  public:
    explicit PasswordCloner(u8* cryptKey) { this->cryptKey = cryptKey; }

    Str GetPassword(Str /*path*/, u8* /*fileDigest*/, u8 decryptionKeyOut[32], bool* saveKey) override {
        memcpy(decryptionKeyOut, cryptKey, 32);
        *saveKey = true;
        return {};
    }
};

// A copy of a PDF with unsaved changes (filled in form fields, annotations),
// loaded from the document as it is in memory: the file doesn't have them
// (#6556). Unencrypted, since the copy never leaves this process. nullptr if
// nothing is unsaved.
static EngineMupdf* CloneUnsavedPdf(EngineMupdf* e) {
    fz_context* ctx = e->Ctx();
    fz_buffer* buf = nullptr;
    fz_output* out = nullptr;
    fz_var(buf);
    fz_var(out);
    {
        ScopedRecursiveMutex scope(&e->docLock);
        if (!e->pdfdoc || !pdf_has_unsaved_changes(ctx, e->pdfdoc)) {
            return nullptr;
        }
        fz_try(ctx) {
            pdf_write_options opts{};
            opts.permissions = ~0;
            opts.do_encrypt = PDF_ENCRYPT_NONE;
            buf = fz_new_buffer(ctx, 1024 * 1024);
            out = fz_new_output_with_buffer(ctx, buf);
            pdf_write_document(ctx, e->pdfdoc, out, &opts);
            fz_close_output(ctx, out);
        }
        fz_always(ctx) {
            fz_drop_output(ctx, out);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            logf("CloneUnsavedPdf: writing '%s' to memory failed\n", e->FilePath());
            fz_drop_buffer(ctx, buf);
            return nullptr;
        }
    }
    u8* data = nullptr;
    size_t n = fz_buffer_storage(ctx, buf, &data);
    auto* clone = (EngineMupdf*)CreateEngineMupdfFromData(Str((char*)data, (int)n), e->FilePath(), nullptr);
    fz_drop_buffer(ctx, buf);
    return clone;
}

static Str ReadPdfStreamData(EngineMupdf* e);

EngineBase* EngineMupdf::Clone() {
    // use this document's encryption key (if any) to load the clone
    u8 cryptKey[32]{};
    bool hasCryptKey = false;
    PasswordCloner* pwdUI = nullptr;
    {
        ScopedRecursiveMutex scope(&docLock);
        auto* ctx = Ctx();
        if (pdfdoc) {
            u8* key = pdf_crypt_key(ctx, pdfdoc->crypt);
            if (key) {
                memcpy(cryptKey, key, sizeof(cryptKey));
                hasCryptKey = true;
            }
        }
    }
    if (hasCryptKey) {
        pwdUI = new PasswordCloner(cryptKey);
    }

    // prefer re-loading from the file: it streams large documents on demand
    // rather than copying them, and is the cheapest path when the file is present.
    EngineMupdf* clone = CloneUnsavedPdf(this);
    if (!clone && FilePath() && !isOfficePreview) {
        clone = new EngineMupdf();
        if (!clone->Load(FilePath(), pwdUI, GuessFileTypeFromName(defaultExt, true))) {
            delete clone;
            clone = nullptr;
        }
    }
    // The file may have been moved or deleted after opening. mupdf can no longer
    // re-open a file stream, but documents loaded fully into memory (those under
    // kMaxMemoryFileSize) still hold their bytes, so clone from those instead of
    // the missing file. This is what let e.g. printing a moved/deleted PDF keep
    // working before the port (issue #5790); GetFileData() is PDF-only.
    if (!clone) {
        Str data = isOfficePreview ? ReadPdfStreamData(this) : GetFileData();
        if (isOfficePreview) {
            clone = (EngineMupdf*)CreateOfficePreview(data, FilePath());
        } else if (data) {
            clone = (EngineMupdf*)CreateEngineMupdfFromData(data, FilePath(), pwdUI);
        }
        str::Free(data);
    }
    if (!clone) {
        logf("EngineMupdf::Clone() failed for '%s'\n", FilePath() ? FilePath() : StrL("(null)"));
        delete pwdUI;
        return nullptr;
    }
    delete pwdUI;

    TempStr layers;
    {
        ScopedRecursiveMutex scope(&docLock);
        clone->disableAntiAlias = disableAntiAlias;
        clone->disableAutoLinks = disableAutoLinks;
        clone->cadDetectDone = cadDetectDone;
        clone->cadDetectEnable = cadDetectEnable;
        clone->cadDetectScore = cadDetectScore;
        clone->cadRasterDominant = cadRasterDominant;
        clone->cadHairlineVector = cadHairlineVector;
        clone->cadEnhanceOverride = cadEnhanceOverride;
        layers = str::DupTemp(layerStates);

        if (!decryptionKey.s && pdfdoc && pdfdoc->crypt) {
            clone->decryptionKey = Str();
        }
    }
    // printing and thumbnails show the layers as the document does on screen
    EngineMupdfSetLayerStates(clone, layers);

    return clone;
}

// File names ending in :<digits> are interpreted as containing
// embedded PDF documents (the digits is stream number of the embedded file stream)
TempStr ParseEmbeddedStreamNumber(Str path, int* streamNoOut) {
    int streamNo = -1;
    Str path2 = str::DupTemp(path);
    Str streamNoStr = ParseEmbeddedPdfName(path2).streamNoStr;
    if (streamNoStr) {
        Str rest = str::Parse(streamNoStr, ":%d", &streamNo);
        bool hasAttachmentName = str::StartsWith(rest, StrL(":attachname="));
        // there shouldn't be any left unparsed data except attachment name metadata
        ReportIf(!rest.s || (rest.s[0] && !hasAttachmentName));
        if (!rest.s || (rest.s[0] && !hasAttachmentName)) {
            streamNo = -1;
        }
        if (hasAttachmentName) {
            path2 = Str(path2.s, (int)(rest.s - path2.s));
        }
        // truncate at ':' to create a filesystem path
        path2 = Str(path2.s, (int)(streamNoStr.s - path2.s));
    }
    *streamNoOut = streamNo;
    return path2;
}

Str EngineMupdf::LoadStreamFromPDFFile(Str filePath) {
    auto* ctx = Ctx();
    int streamNo = -1;
    TempStr fnCopy = ParseEmbeddedStreamNumber(filePath, &streamNo);
    if (streamNo < 0) {
        return {};
    }

    bool ok = Load(fnCopy, nullptr);
    if (!ok) {
        return {};
    }

    if (!pdfdoc || !pdf_obj_num_is_stream(ctx, pdfdoc, streamNo)) {
        return {};
    }

    fz_buffer* buffer = nullptr;
    fz_var(buffer);
    fz_try(ctx) {
        buffer = pdf_load_stream_number(ctx, pdfdoc, streamNo);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return {};
    }
    Str res;
    if (buffer->len > 0) {
        res = str::Dup(Str((char*)buffer->data, (int)buffer->len));
    }
    fz_drop_buffer(ctx, buffer);
    return res;
}

// <filePath> should end with embed marks, which is a stream number
// inside pdf file
Str LoadEmbeddedPDFFile(Str filePath) {
    EngineMupdf* engine = new EngineMupdf();
    auto res = engine->LoadStreamFromPDFFile(filePath);
    SafeEngineRelease(&engine);
    return res;
}

// a text file's chapter headings: at least this many make it a book with a TOC
constexpr int kMinTxtChapters = 2;
constexpr int kMaxTxtHeadingCodepoints = 80;

// Splits off the first word: letters, digits and '-' (twenty-one).
static Str TxtFirstWord(Str s, Str* rest) {
    int i = 0;
    while (i < s.len && (str::IsAlNum(s.s[i]) || s.s[i] == '-' || (u8)s.s[i] >= 0x80)) {
        i++;
    }
    *rest = Str(s.s + i, s.len - i);
    return Str(s.s, i);
}

static bool IsTxtNumberWord(Str w) {
    static const SeqStrings kWords =
        "one\0two\0three\0four\0five\0six\0seven\0eight\0nine\0ten\0eleven\0twelve\0thirteen\0fourteen\0"
        "fifteen\0sixteen\0seventeen\0eighteen\0nineteen\0twenty\0thirty\0forty\0fifty\0sixty\0seventy\0"
        "eighty\0ninety\0hundred\0";
    // twenty-one
    for (Str rest = w; rest;) {
        Str part;
        str::CutChar(rest, '-', &part, &rest);
        if (SeqStrIndexI(kWords, part) < 0) {
            return false;
        }
    }
    return len(w) > 0;
}

// 12, IV, Three, twenty-one
static bool IsTxtChapterNumber(Str w) {
    if (len(w) == 0) {
        return false;
    }
    bool digits = true;
    bool roman = true;
    for (int i = 0; i < w.len; i++) {
        digits = digits && str::IsDigit(w.s[i]);
        roman = roman && str::ContainsChar(StrL("IVXLCDMivxlcdm"), w.s[i]);
    }
    return digits || roman || IsTxtNumberWord(w);
}

// "Chapter 12", "CHAPTER IV. Title", "Part Two", "Prologue", "Глава 3"
static bool IsTxtLatinHeading(Str line) {
    static const SeqStrings kNumbered = "chapter\0part\0book\0";
    static const SeqStrings kNamed = "prologue\0epilogue\0preface\0foreword\0introduction\0afterword\0";
    Str rest;
    Str word = TxtFirstWord(line, &rest);
    if (SeqStrIndexI(kNamed, word) >= 0) {
        // alone, or followed by punctuation and a title ("Prologue: The Fall")
        return len(rest) == 0 || !str::IsAlNum(rest.s[0]);
    }
    if (str::Eq(word, StrL("Глава")) || str::Eq(word, StrL("ГЛАВА"))) {
        return len(rest) > 1 && rest.s[0] == ' ';
    }
    if (SeqStrIndexI(kNumbered, word) < 0 || len(rest) < 2 || rest.s[0] != ' ') {
        return false;
    }
    Str num = TxtFirstWord(Str(rest.s + 1, rest.len - 1), &rest);
    return IsTxtChapterNumber(num) && (len(rest) == 0 || !str::IsAlNum(rest.s[0]));
}

// is code point c one of the characters of UTF-8 string chars
static bool Utf8HasCodepoint(Str chars, int c) {
    for (int i = 0; i < chars.len;) {
        if (Utf8CodepointNext(chars, i) == c) {
            return true;
        }
    }
    return false;
}

// "第十二章 标题", "第3回", "楔子"
static bool IsTxtCjkHeading(Str line) {
    static const SeqStrings kNamed = "序章\0楔子\0尾声\0番外\0后记\0序言\0前言\0引子\0";
    for (Str name = SeqStrFirst(kNamed); name; name = SeqStrNext(name)) {
        if (str::StartsWith(line, name)) {
            return true;
        }
    }
    Str rest = line;
    if (!str::TrimPrefix(rest, StrL("第"))) {
        return false;
    }
    int nDigits = 0;
    int i = 0;
    while (i < rest.len) {
        int next = i;
        int c = Utf8CodepointNext(rest, next);
        bool isNumeral = (c >= '0' && c <= '9') || (c >= 0xFF10 && c <= 0xFF19) ||
                         Utf8HasCodepoint(StrL("〇零一二三四五六七八九十百千万两"), c);
        if (!isNumeral) {
            break;
        }
        nDigits++;
        i = next;
    }
    if (nDigits == 0) {
        return false;
    }
    int c = Utf8CodepointAtByte(rest, i);
    return c != 0 && Utf8HasCodepoint(StrL("章回卷节集部篇"), c);
}

static bool IsBlankTxtLine(Str line) {
    str::TrimWsBoth(line);
    return len(line) == 0;
}

// Indexes of the lines that are chapter headings. A CJK heading is distinctive
// enough on its own; a Latin one must stand alone between blank lines.
static void FindTxtChapterLines(const StrVec& lines, Vec<int>& out) {
    int n = len(lines);
    for (int i = 0; i < n; i++) {
        Str line = lines.At(i);
        str::TrimWsBoth(line);
        // full-width spaces indent Chinese text
        while (str::TrimPrefix(line, StrL("\xE3\x80\x80"))) {
        }
        if (len(line) == 0 || Utf8CodepointCount(line) > kMaxTxtHeadingCodepoints) {
            continue;
        }
        if (IsTxtCjkHeading(line)) {
            VecAppend(out, i);
            continue;
        }
        bool blankBefore = i == 0 || IsBlankTxtLine(lines.At(i - 1));
        bool blankAfter = i == n - 1 || IsBlankTxtLine(lines.At(i + 1));
        if (blankBefore && blankAfter && IsTxtLatinHeading(line)) {
            VecAppend(out, i);
        }
    }
}

static Str TxtFileToHTML(Str path) {
    Str fd = file::ReadFileWithArena(path, GetTempArena());
    if (len(fd) == 0) {
        return {};
    }

    AtomicIntInc(&gAllowAllocFailure);
    AutoCall decAllowAlloc(AtomicIntDec, &gAllowAllocFailure);

    // the page is UTF-8 HTML; a UTF-16 BOM wouldn't be at the start for mupdf to see
    TempStr data = DecodeTextToUtf8Temp(fd);
    if (len(data) == 0) {
        return {};
    }
    data = str::ReplaceTemp(data, StrL("&"), StrL("&amp;"));
    if (len(data) == 0) {
        return {};
    }
    data = str::ReplaceTemp(data, StrL(">"), StrL("&gt;"));
    if (len(data) == 0) {
        return {};
    }
    data = str::ReplaceTemp(data, StrL("<"), StrL("&lt;"));
    if (len(data) == 0) {
        return {};
    }

    str::Builder d;
    d.Append(StrL(R"(<html>
    <head>
<meta charset="utf-8">
<style>
    pre {
        white-space: pre-wrap;
    }
    h2 {
        font-size: 1.2em;
    }
</style>
    </head>
<body>
    <pre>)"));

    // chapter headings become <h2>, which mupdf makes the table of contents
    StrVec lines;
    Split(&lines, data, StrL("\n"));
    Vec<int> chapters;
    FindTxtChapterLines(lines, chapters);
    bool ok = true;
    if (len(chapters) < kMinTxtChapters) {
        ok = d.Append(data);
    } else {
        int next = 0;
        for (int i = 0; i < len(lines); i++) {
            Str line = lines.At(i);
            if (next < len(chapters) && chapters[next] == i) {
                next++;
                str::TrimWsBoth(line);
                d.Append(StrL("</pre><h2>"));
                d.Append(line);
                d.Append(StrL("</h2><pre>"));
                continue;
            }
            ok = ok && d.Append(line);
            if (i < len(lines) - 1) {
                d.AppendChar('\n');
            }
        }
    }
    if (!ok) {
        return {};
    }
    d.Append(StrL(R"(</pre>
</body>
</html>)"));
    return d.TakeStr();
}

static Str PalmDocToHTML(Str path) {
    auto* doc = PalmDoc::CreateFromFile(path);
    if (!doc) {
        return {};
    }
    // Copy the HTML before deleting its owner.
    Str html = str::Dup(ToStr(doc->htmlData));
    delete doc;
    return html;
}

bool EngineMupdf::Load(Str path, PasswordUI* pwdUI) {
    return Load(path, pwdUI, FileType::Unknown);
}

// kindHint only overrides the name for OFD and SVG, which are detected by content (e.g. a renamed .zip)
bool EngineMupdf::Load(Str path, PasswordUI* pwdUI, FileType kindHint) {
    bool ok;
    auto* ctx = Ctx();
    ReportIf(FilePath() || _doc);
    if (!ctx) {
        return false;
    }
    SetFilePath(path);

    auto ext = path::GetExtTemp(path);
    str::ReplaceWithCopy(&defaultExt, ext);

    int streamNo = -1;
    TempStr fnCopy = ParseEmbeddedStreamNumber(path, &streamNo);

    FileType kind = kindHint == FileType::Ofd ? kindHint : GuessFileTypeFromName(path);
    if (kind == FileType::Epub && path::IsDirectory(path)) {
        str::ReplaceWithCopy(&defaultExt, StrL(".epub"));
        return LoadFromStream(nullptr, StrL("book.epub"), pwdUI, true) && FinishLoading();
    }
    auto loadHtml = [&](Str data) {
        if (len(data) == 0) {
            return false;
        }
        fz_buffer* buf = fz_new_buffer_from_copied_data(ctx, (const u8*)data.s, (size_t)data.len);
        fz_stream* file = fz_open_buffer(ctx, buf);
        fz_drop_buffer(ctx, buf);
        str::Free(data);
        TempStr nameHint = str::JoinTemp(path, StrL(".html"));
        return LoadFromStream(file, nameHint, pwdUI) && FinishLoading();
    };

    // show .txt, .xml and other text files as plain text
    // using html engine
    if (kind == FileType::Txt) {
        return loadHtml(TxtFileToHTML(path));
    }

    if (str::EqI(ext, StrL(".pdb"))) {
        return loadHtml(PalmDocToHTML(path));
    }

    auto timeStart = TimeGet();
    i64 fileSize = file::GetSize(fnCopy);
    FILETIME fileTime = file::GetModificationTime(fnCopy);
    fz_stream* file = FzOpenOrReadFile(ctx, fnCopy, &fileBytes);
    // A .zip suffix would give MuPDF's comic handler priority over OFD.
    Str streamName = kind == FileType::Ofd ? StrL("file.ofd") : FilePath();
    if (kindHint == FileType::Svg && kind != FileType::Svg) {
        // an SVG found by its content, under another extension: MuPDF's own
        // content check misses some (a BOM, an Illustrator DOCTYPE)
        streamName = str::JoinTemp(path, StrL(".svg"));
    }
    ok = LoadFromStream(file, streamName, pwdUI);
    if (!ok) {
        return false;
    }

    if (streamNo < 0) {
        ok = FinishLoading();
        if (ok) {
            fileSizeAtLoad = fileSize;
            fileTimeAtLoad = fileTime;
            // a big file is read on demand: every read waits on the drive
            if (fileSize >= kMaxMemoryFileSize) {
                logf("EngineMupdf::Load: '%s', %d MB on %s, in memory: %d, opened in %.1f ms\n", fnCopy,
                     (int)(fileSize >> 20), path::StorageInfoTemp(fnCopy), (int)(fileBytes != nullptr),
                     TimeSinceInMs(timeStart));
            }
            return true;
        }
        // the retry below strips garbage: the bytes no longer match the file
        fz_drop_buffer(ctx, fileBytes);
        fileBytes = nullptr;
        fz_drop_document(ctx, _doc);
        _doc = nullptr;
        pdfdoc = nullptr;
        file = FzReadMaybeFixPDF(ctx, FilePath());
        if (!file) {
            return false;
        }
        ok = LoadFromStream(file, streamName, pwdUI);
        if (!ok) {
            return false;
        }
        return FinishLoading();
    }

    // load a stream from inside a pdf document
    // LoadFromStream dropped file: only a pdf stream can replace it
    pdfdoc = pdf_specifics(ctx, _doc);
    if (!pdfdoc) {
        return false;
    }
    if (!pdf_obj_num_is_stream(ctx, pdfdoc, streamNo)) {
        return false;
    }

    fz_buffer* buffer = nullptr;
    fz_var(buffer);
    fz_try(ctx) {
        buffer = pdf_load_stream_number(ctx, pdfdoc, streamNo);
        file = fz_open_buffer(ctx, buffer);
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, buffer);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return false;
    }

    fz_drop_document(ctx, _doc);
    _doc = nullptr;
    pdfdoc = nullptr;

    if (!LoadFromStream(file, FilePath(), pwdUI)) {
        return false;
    }

    return FinishLoading();
}

// is implemented in SumatraPDF.exe, PdfFilter and PdfPreview
// TODO: allow setting per
extern EBookUI* GetEBookUI();
// per-document overrides (FileStates -> EBookUI), null unless the document has them
extern FileEBookUI* GetFileEBookUI(Str filePath);

static TempStr EbookLineSpacingCssTemp(float lineSpacing) {
    if (!(lineSpacing >= 0.5f && lineSpacing <= 5.f)) {
        return {};
    }
    return fmt("body, body * { line-height: %g !important; }\n", lineSpacing);
}

// user CSS with !important beats the publisher's font-family (issue #3138) and,
// because it comes from the user stylesheet, also inline style="font-family:..."
// attributes (issue #4600).
// the element list has to be this long because font-family only reaches text
// whose own element matches: publishers routinely put the font on a <span> or
// another inline element. pre, code, kbd, samp and tt are left out on purpose,
// so code stays monospace
static TempStr DocumentFontCssTemp(Str fontName) {
    if (len(fontName) == 0) {
        return {};
    }
    return fmt(
        "body, p, div, span, a, em, strong, b, i, u, s, small, big, sub, sup, "
        "li, ol, ul, dl, dt, dd, td, th, caption, table, "
        "h1, h2, h3, h4, h5, h6, blockquote, q, cite, "
        "section, article, aside, header, footer, nav, main, figure, figcaption, "
        "label, center, font { font-family: \"%s\" !important; }\n",
        fontName);
}

// mupdf lays reflowable text into the page minus the @page margins (its own
// default is "@page{margin:3em 2em}"), so that rule is the lever for how much
// white space surrounds the text. The setting is in points like LayoutDx and
// FontSize, so it gets the same DPI scaling: mupdf reads a CSS pt as one of the
// units the page size and font are already expressed in.
// 1, 2 or 4 values, meaning what they do in CSS (all / vertical horizontal /
// top right bottom left); anything else is ignored rather than half-applied
static TempStr EbookMarginCssTemp(const Vec<float>* margin, int displayDPI) {
    int n = margin ? len(*margin) : 0;
    if (n != 1 && n != 2 && n != 4) {
        return {};
    }
    TempStr vals;
    for (int i = 0; i < n; i++) {
        float v = (*margin)[i];
        if (!(v >= 0 && v <= 200)) {
            return {};
        }
        TempStr one = fmt("%gpt", DpiScale(v, displayDPI));
        vals = vals ? str::JoinTemp(vals, StrL(" "), one) : one;
    }
    return fmt("@page { margin: %s !important; }\n", vals);
}

// the user CSS we generate from the ebook settings: what the Ebook Settings
// dialog shows in its preview, so the two can't drift apart. The built-in
// img { height: auto } fix (#5805) is not part of it -- that one is ours, not
// something the user configured
TempStr EbookGeneratedCssTemp(Str fontName, const Vec<float>* margin, float lineSpacing, int displayDPI) {
    TempStr res = DocumentFontCssTemp(EbookFontNameFromSetting(fontName));
    TempStr parts[] = {EbookMarginCssTemp(margin, displayDPI), EbookLineSpacingCssTemp(lineSpacing)};
    for (TempStr part : parts) {
        if (len(part) == 0) {
            continue;
        }
        res = res ? str::JoinTemp(res, part) : part;
    }
    return res;
}

#if IS_DEBUG
bool EngineMupdf_UnitTestEbookLineSpacingCss() {
    return len(EbookLineSpacingCssTemp(0)) == 0 && len(EbookLineSpacingCssTemp(0.49f)) == 0 &&
           len(EbookLineSpacingCssTemp(5.01f)) == 0 &&
           str::Eq(EbookLineSpacingCssTemp(1.5f), StrL("body, body * { line-height: 1.5 !important; }\n"));
}

bool EngineMupdf_UnitTestEbookFontFamilyCss() {
    if (DocumentFontCssTemp({})) {
        return false;
    }
    TempStr css = DocumentFontCssTemp(StrL("Segoe UI"));
    if (!str::Contains(css, StrL("font-family: \"Segoe UI\" !important;"))) {
        return false;
    }
    // the elements publishers actually hang fonts off, and no monospace ones
    return str::Contains(css, StrL("span,")) && str::Contains(css, StrL("div,")) && str::Contains(css, StrL("li,")) &&
           !str::Contains(css, StrL("pre,")) && !str::Contains(css, StrL("code,"));
}
#endif

// the reflow settings that actually reach mupdf, after a document's own
// FileStates -> EBookUI block (if any) has overridden the global EBookUI
// section. A per-document field is "unset" when it's empty or 0, so a document
// can override just the font and inherit the rest (issue #4600)
struct EBookUISettings {
    Str fontName;
    float fontSize;
    const Vec<float>* margin; // not owned; empty or null means unset
    float lineSpacing;
    float layoutDx;
    float layoutDy;
    bool ignoreDocumentCSS;
    Str customCSS;
};

static EBookUISettings MergeEBookUI(const EBookUI* global, const FileEBookUI* perFile) {
    EBookUISettings res{};
    res.fontName = global->fontName;
    res.fontSize = global->fontSize;
    res.margin = global->margin;
    res.lineSpacing = global->lineSpacing;
    res.layoutDx = global->layoutDx;
    res.layoutDy = global->layoutDy;
    res.ignoreDocumentCSS = global->ignoreDocumentCSS;
    res.customCSS = global->customCSS;
    if (!perFile) {
        return res;
    }
    if (perFile->fontName) {
        res.fontName = perFile->fontName;
    }
    if (perFile->fontSize > 0) {
        res.fontSize = perFile->fontSize;
    }
    if (perFile->margin && len(*perFile->margin) > 0) {
        res.margin = perFile->margin;
    }
    if (perFile->lineSpacing > 0) {
        res.lineSpacing = perFile->lineSpacing;
    }
    if (perFile->layoutDx > 0) {
        res.layoutDx = perFile->layoutDx;
    }
    if (perFile->layoutDy > 0) {
        res.layoutDy = perFile->layoutDy;
    }
    // a tri-state: empty inherits, "true" / "false" (or "yes" / "1") override
    // in both directions, so one document can keep the publisher's CSS even
    // when the global setting ignores it
    if (perFile->ignoreDocumentCSS) {
        res.ignoreDocumentCSS = str::EqI(perFile->ignoreDocumentCSS, StrL("true")) ||
                                str::EqI(perFile->ignoreDocumentCSS, StrL("yes")) ||
                                str::Eq(perFile->ignoreDocumentCSS, StrL("1"));
    }
    if (perFile->customCSS) {
        res.customCSS = perFile->customCSS;
    }
    return res;
}

#if IS_DEBUG
bool EngineMupdf_UnitTestEbookMarginCss() {
    Vec<float> m;
    // nothing set, and 3 values (not a CSS margin), leave mupdf's default alone
    if (EbookMarginCssTemp(nullptr, 96) || EbookMarginCssTemp(&m, 96)) {
        return false;
    }
    VecAppend(m, 1);
    VecAppend(m, 2);
    VecAppend(m, 3);
    if (EbookMarginCssTemp(&m, 96)) {
        return false;
    }
    // 0 is a real value: no margin at all
    VecReset(m);
    VecAppend(m, 0);
    if (!str::Eq(EbookMarginCssTemp(&m, 96), StrL("@page { margin: 0pt !important; }\n"))) {
        return false;
    }
    // one value for all four sides, and points, so it scales with the display
    VecReset(m);
    VecAppend(m, 24);
    if (!str::Eq(EbookMarginCssTemp(&m, 96), StrL("@page { margin: 24pt !important; }\n"))) {
        return false;
    }
    if (!str::Eq(EbookMarginCssTemp(&m, 192), StrL("@page { margin: 48pt !important; }\n"))) {
        return false;
    }
    // two and four values pass through in CSS order
    VecReset(m);
    VecAppend(m, 36);
    VecAppend(m, 24);
    if (!str::Eq(EbookMarginCssTemp(&m, 96), StrL("@page { margin: 36pt 24pt !important; }\n"))) {
        return false;
    }
    VecReset(m);
    VecAppend(m, 1);
    VecAppend(m, 2);
    VecAppend(m, 3);
    VecAppend(m, 4);
    if (!str::Eq(EbookMarginCssTemp(&m, 96), StrL("@page { margin: 1pt 2pt 3pt 4pt !important; }\n"))) {
        return false;
    }
    // out of range is ignored rather than clamped
    VecReset(m);
    VecAppend(m, -1);
    if (EbookMarginCssTemp(&m, 96)) {
        return false;
    }
    VecReset(m);
    VecAppend(m, 200.1f);
    return len(EbookMarginCssTemp(&m, 96)) == 0;
}

// characters of HTML page 0 drawn into a text device, with the cookie's abort set or not
static int HtmlPageCharsDrawn(fz_context* ctx, fz_document* doc, bool abort) {
    fz_page* page = nullptr;
    fz_stext_page* text = nullptr;
    fz_device* dev = nullptr;
    int n = -1;
    fz_var(page);
    fz_var(text);
    fz_var(dev);
    fz_try(ctx) {
        page = fz_load_page(ctx, doc, 0);
        text = fz_new_stext_page(ctx, fz_bound_page(ctx, page));
        dev = fz_new_stext_device(ctx, text, nullptr);
        fz_cookie cookie{};
        cookie.abort = abort ? 1 : 0;
        fz_run_page(ctx, page, dev, fz_identity, &cookie);
        fz_close_device(ctx, dev);
        n = 0;
        for (fz_stext_block* b = text->first_block; b; b = b->next) {
            if (b->type != FZ_STEXT_BLOCK_TEXT) {
                continue;
            }
            for (fz_stext_line* l = b->u.t.first_line; l; l = l->next) {
                for (fz_stext_char* c = l->first_char; c; c = c->next) {
                    n++;
                }
            }
        }
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_stext_page(ctx, text);
        fz_drop_page(ctx, page);
    }
    fz_catch(ctx) {
        n = -1;
    }
    return n;
}

// An HTML / EPUB page render that is aborted (the page scrolled away) stops
// drawing: mupdf's html drawing ignored the cookie (ext/patches/0108).
bool EngineMupdf_UnitTestHtmlDrawAbort() {
    fz_context* ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    if (!ctx) {
        return false;
    }
    fz_register_document_handlers(ctx);
    static const char kHtml[] = "<html><body><p>Some text that is drawn on the page.</p></body></html>";
    fz_buffer* buf = nullptr;
    fz_stream* stm = nullptr;
    fz_document* doc = nullptr;
    int drawn = -1;
    int aborted = -1;
    fz_var(buf);
    fz_var(stm);
    fz_var(doc);
    fz_try(ctx) {
        buf = fz_new_buffer_from_copied_data(ctx, (const u8*)kHtml, sizeof(kHtml) - 1);
        stm = fz_open_buffer(ctx, buf);
        doc = fz_open_document_with_stream(ctx, "page.html", stm);
        drawn = HtmlPageCharsDrawn(ctx, doc, false);
        aborted = HtmlPageCharsDrawn(ctx, doc, true);
    }
    fz_always(ctx) {
        fz_drop_document(ctx, doc);
        fz_drop_stream(ctx, stm);
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    fz_drop_context(ctx);
    if (drawn <= 0 || aborted != 0) {
        fprintf(stderr, "html draw abort: drawn=%d aborted=%d\n", drawn, aborted);
        return false;
    }
    return true;
}

bool EngineMupdf_UnitTestMergeEBookUI() {
    EBookUI g{};
    g.fontName = StrL("Georgia");
    g.fontSize = 10;
    Vec<float> gMargin;
    VecAppend(gMargin, 24);
    g.margin = &gMargin;
    g.lineSpacing = 1.5f;
    g.layoutDx = 400;
    g.layoutDy = 600;
    g.ignoreDocumentCSS = true;
    g.customCSS = StrL("p { color: red }");

    // no per-document block: the global values, unchanged
    EBookUISettings s = MergeEBookUI(&g, nullptr);
    if (!str::Eq(s.fontName, StrL("Georgia")) || s.fontSize != 10 || !s.ignoreDocumentCSS) {
        return false;
    }
    // an empty block inherits everything
    FileEBookUI f{};
    s = MergeEBookUI(&g, &f);
    if (!str::Eq(s.fontName, StrL("Georgia")) || s.fontSize != 10 || s.margin != &gMargin || s.lineSpacing != 1.5f ||
        s.layoutDx != 400 || s.layoutDy != 600 || !s.ignoreDocumentCSS ||
        !str::Eq(s.customCSS, StrL("p { color: red }"))) {
        return false;
    }
    // set fields win, the rest still inherits
    f.fontName = StrL("Segoe UI");
    f.fontSize = 14;
    Vec<float> fMargin; // this document has no margin at all, the global one has 24pt
    VecAppend(fMargin, 0);
    f.margin = &fMargin;
    f.ignoreDocumentCSS = StrL("false");
    s = MergeEBookUI(&g, &f);
    if (!str::Eq(s.fontName, StrL("Segoe UI")) || s.fontSize != 14 || s.margin != &fMargin || s.lineSpacing != 1.5f) {
        return false;
    }
    // the tri-state can turn the global true back off
    return !s.ignoreDocumentCSS;
}

static TempStr AssemblePdfTemp(const char* const* objs, int nObjs) {
    str::Builder b;
    b.Append(StrL("%PDF-1.4\n"));
    Vec<int> offs;
    VecReserve(offs, nObjs);
    for (int i = 0; i < nObjs; i++) {
        VecAppend(offs, len(b));
        b.Append(fmt("%d 0 obj\n%s\nendobj\n", i + 1, Str(objs[i])));
    }
    int xref = len(b);
    b.Append(fmt("xref\n0 %d\n0000000000 65535 f \n", nObjs + 1));
    for (int i = 0; i < nObjs; i++) {
        b.Append(fmt("%010d 00000 n \n", offs[i]));
    }
    b.Append(fmt("trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n", nObjs + 1, xref));
    b.Append(StrL("%%EOF\n"));
    return ToStrTemp(b);
}

// GetTextForPage() hands out pointers that word count and search keep across
// calls; an edit invalidating the page's text must not free them under them
bool EngineBase_UnitTestTextOutlivesInvalidate() {
    const char* objs[] = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Count 1 /Kids [3 0 R] /MediaBox [0 0 612 792] >>",
        "<< /Type /Page /Parent 2 0 R /Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>",
        "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
        "<< /Length 42 >>\nstream\nBT /F1 24 Tf 72 700 Td (Invalidated) Tj ET\nendstream",
    };
    TempStr pdf = AssemblePdfTemp(objs, dimof(objs));
    EngineBase* engine = CreateEngineMupdfFromData(pdf, StrL("text.pdf"), nullptr);
    if (!engine) {
        return false;
    }
    Rect* coords = nullptr;
    int n = 0;
    Str text = engine->GetTextForPage(1, &n, &coords);
    TempStr copy = str::DupTemp(text);
    bool ok = str::Contains(text, StrL("Invalidated")) && n > 0 && coords;
    Rect firstCoord = ok ? coords[0] : Rect{};

    engine->InvalidateTextForPage(1);
    ok = ok && str::Eq(text, copy) && coords[0] == firstCoord;

    // the page extracts again after invalidation
    Str again = engine->GetTextForPage(1);
    ok = ok && str::Contains(again, StrL("Invalidated"));
    SafeEngineRelease(&engine);
    return ok;
}

// a code point above 255 after "10." is not a digit, and must not reach isdigit()
bool EngineMupdf_UnitTestDoi() {
    Utf8PageText good = MakeUtf8PageTextTemp(StrL("10.1234/abc def"));
    if (LinkifyFindDoiEndOff(0, good) != 11) {
        return false;
    }
    Utf8PageText notDoi = MakeUtf8PageTextTemp(StrL("10.\xc5\x82\xc3\xb3"));
    return LinkifyFindDoiEndOff(0, notDoi) == -1;
}

bool EngineMupdf_UnitTestPageLabels() {
    const char* objs[] = {
        "<< /Type /Catalog /Pages 2 0 R /PageLabels << /Nums [0 << /S /r >> 3 << /S /D >>] >> >>",
        "<< /Type /Pages /Count 5 /Kids [3 0 R 4 0 R 5 0 R 6 0 R 7 0 R] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
    };
    TempStr pdf = AssemblePdfTemp(objs, dimof(objs));
    EngineBase* engine = CreateEngineMupdfFromData(pdf, StrL("labels.pdf"), nullptr);
    if (!engine) {
        return false;
    }
    bool ok = engine->hasPageLabels && engine->PageCount() == 5 && engine->LogicalPageCount() == 2;
    ok = ok && str::Eq(engine->GetPageLabelTemp(1), StrL("i"));
    ok = ok && str::Eq(engine->GetPageLabelTemp(2), StrL("ii"));
    ok = ok && str::Eq(engine->GetPageLabelTemp(3), StrL("iii"));
    ok = ok && str::Eq(engine->GetPageLabelTemp(4), StrL("1"));
    ok = ok && str::Eq(engine->GetPageLabelTemp(5), StrL("2"));
    ok = ok && engine->GetPageByLabel(StrL("i")) == 1;
    ok = ok && engine->GetPageByLabel(StrL("1")) == 4;
    ok = ok && engine->GetPageByLabel(StrL("2")) == 5;
    SafeEngineRelease(&engine);
    return ok;
}
#endif

// can mupdf turn this font-family into a font? mirrors fz_load_html_font():
// a builtin (base-14 and friends), a system font, or a CSS generic family.
// used to tell the user their EBookUI.FontName didn't take (issue #4600)
static bool EbookFontIsAvailable(fz_context* ctx, Str fontName) {
    const char* name = CStrTemp(fontName);
    if (str::EqI(Str(name), StrL("serif")) || str::EqI(Str(name), StrL("sans-serif")) ||
        str::EqI(Str(name), StrL("monospace"))) {
        return true;
    }
    int size = 0;
    if (fz_lookup_builtin_font(ctx, name, 0, 0, &size)) {
        return true;
    }
    fz_font* font = nullptr;
    fz_try(ctx) {
        font = fz_load_system_font(ctx, name, 0, 0, 0);
    }
    fz_catch(ctx) {
        fz_ignore_error(ctx);
        font = nullptr;
    }
    if (!font) {
        return false;
    }
    fz_drop_font(ctx, font);
    return true;
}

// Expose the same regular files to MuPDF and to the EPUB metadata reader.
// Resolve each URL through the index before opening a file on demand.
struct EpubDirectory {
    fz_archive base;
    Archive* files;
};

static const char* EpubEntryPathTemp(fz_archive* arch, const char* name) {
    auto* files = ((EpubDirectory*)arch)->files;
    int id = files->GetFileId(Str(name));
    if (id < 0) {
        return nullptr;
    }
    return CStrTemp(path::JoinTemp(files->archivePath_, files->GetFileInfos()[id]->name));
}

static fz_archive* OpenEpubDirectory(fz_context* ctx, Str path) {
    auto* dir = fz_new_derived_archive(ctx, nullptr, EpubDirectory);
    dir->files = OpenDirectoryArchive(path);
    auto* arch = &dir->base;
    arch->format = "dir";
    arch->drop_archive = [](fz_context*, fz_archive* a) { delete ((EpubDirectory*)a)->files; };
    arch->count_entries = [](fz_context*, fz_archive* a) { return len(((EpubDirectory*)a)->files->GetFileInfos()); };
    arch->list_entry = [](fz_context*, fz_archive* a, int idx) -> const char* {
        const auto& files = ((EpubDirectory*)a)->files->GetFileInfos();
        return idx >= 0 && idx < len(files) ? files[idx]->name.s : nullptr;
    };
    arch->has_entry = [](fz_context*, fz_archive* a, const char* name) -> int {
        return ((EpubDirectory*)a)->files->GetFileId(Str(name)) >= 0;
    };
    arch->read_entry = [](fz_context* c, fz_archive* a, const char* name) {
        const char* file = EpubEntryPathTemp(a, name);
        return file ? fz_try_read_file(c, file) : nullptr;
    };
    arch->open_entry = [](fz_context* c, fz_archive* a, const char* name) {
        const char* file = EpubEntryPathTemp(a, name);
        return file ? fz_try_open_file(c, file) : nullptr;
    };
    return arch;
}

// stm is either freed or retained via _doc
bool EngineMupdf::LoadFromStream(fz_stream* stm, Str nameHint, PasswordUI* pwdUI, bool epubDir) {
    if (!stm && !epubDir) {
        return false;
    }
    // a 3rd-party DLL might have unmasked fp exceptions on this thread, which
    // would crash mupdf on benign NaN comparisons e.g. in pdf_resolve_link_dest()
#if OS_WIN
    MaskFpExceptions();
#endif
    auto* ctx = Ctx();

    float ldx = layoutA5DxPt;
    float ldy = layoutA5DyPt;
    // a DOCX is laid out on its own paper, in points like its text, so nothing
    // in its layout is scaled for the display
    float paperDx = 0, paperDy = 0;
    bool isPaper = false;
    fz_var(isPaper);
    fz_try(ctx) {
        isPaper = stm && docx_page_size(ctx, stm, &paperDx, &paperDy) != 0;
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    int layoutDPI = displayDPI;
    if (isPaper) {
        ldx = paperDx;
        ldy = paperDy;
        layoutDPI = 96;
    }
    float lfontDy = layoutFontEm;
    if (!str::EndsWithI(nameHint, StrL(".epub"))) {
        lfontDy = 8.f;
    }

    // mupdf 1.28 replaced the global fz_set_user_css / fz_set_use_document_css
    // with per-document styling via fz_style_document (applied after the
    // document is opened, before fz_layout_document)
    //
    // Default user CSS: many EPUBs (and other reflow docs) set
    //   img { width: 100%; height: 100%; }
    // which collapses images in MuPDF's reflow layout when the containing
    // block has no fixed height — images vanish or sit on top of text (#5805).
    // Force auto height and a width cap; applied after publisher CSS so it
    // overrides with !important. User CustomCSS is appended after this.
    TempStr userCss = StrL("img { height: auto !important; max-width: 100% !important; }\n");
    int usePublisherCss = 1; // use the document's own (publisher) CSS by default
    FileType kind = GuessFileTypeFromName(nameHint, true);
    bool webDoc = kind == FileType::Markdown || kind == FileType::HTML;
    Str requestedFontName; // the font name, checked for existence after layout
    bool preserveMarkdownBreaks = false;
    auto* eBookUI = webDoc ? nullptr : GetEBookUI();
    if (webDoc) {
        WebDocStyle style = GetWebDocStyle(kind);
        preserveMarkdownBreaks = kind == FileType::Markdown && style.preserveLineBreaks;
        requestedFontName = style.fontName;
        userCss = str::JoinTemp(userCss, DocumentFontCssTemp(requestedFontName),
                                WebDocMetricsCssTemp(style, DpiScale(style.fontSize, displayDPI)));
    } else if (eBookUI) {
        // FileStates -> EBookUI overrides the global section for this document
        EBookUISettings s = MergeEBookUI(eBookUI, GetFileEBookUI(FilePath()));
        // accept any reasonable font size; the old upper bound of 30 made
        // larger sizes silently revert to the default (#2276). 256 is just a
        // sanity cap to reject garbage values.
        if (s.fontSize > 6 && s.fontSize < 256) {
            lfontDy = s.fontSize;
        }
        if (s.layoutDx > 100) {
            ldx = s.layoutDx;
        }
        if (s.layoutDy > 100) {
            ldy = s.layoutDy;
        } else if (gEbookLayoutAspect > 0 && !isPaper) {
            // after any LayoutDx override, so the user still sets line length
            ldy = limitValue(ldx * gEbookLayoutAspect, 150.f, 5000.f);
        }
        requestedFontName = EbookFontNameFromSetting(s.fontName);
        TempStr generated = EbookGeneratedCssTemp(s.fontName, s.margin, s.lineSpacing, layoutDPI);
        if (generated) {
            userCss = str::JoinTemp(generated, userCss);
        }
        if (s.customCSS) {
            userCss = str::JoinTemp(userCss, s.customCSS);
        }
        usePublisherCss = s.ignoreDocumentCSS ? 0 : 1;
    }
    ebookUserCss = str::Dup(arena, userCss);
    ebookPublisherCss = usePublisherCss;
    Color themePageBg;
    TempStr themeCss = ReflowDocumentThemeCssTemp(themePageBg);
    if (themeCss) {
        userCss = str::JoinTemp(userCss, themeCss);
    }
    const char* userCssZ = CStrTemp(userCss);

    float dx, dy, fontDy;
    _doc = nullptr;
    fz_archive* dir = nullptr;
    fz_var(dx);
    fz_var(dy);
    fz_var(fontDy);
    fz_var(dir);
    // a synthesized name for the stream (e.g. "<path>.html"), never a directory
    const char* nameHintZ = CStrTemp(nameHint);
    // the file's folder, for its relative images (<img src="pic.png">); an HTML
    // file opened without it showed none
    if (webDoc) {
        TempStr parentDir = path::GetDirTemp(nameHint);
        if (len(parentDir) > 0) {
            fz_try(ctx) {
                dir = fz_open_directory(ctx, CStrTemp(parentDir));
            }
            fz_catch(ctx) {
                dir = nullptr;
                fz_report_error(ctx);
            }
        }
    }
    fz_try(ctx) {
        if (epubDir) {
            dir = OpenEpubDirectory(ctx, FilePath());
        }
        // docx_to_html puts the pictures here, so the layout reads them by name
        // instead of from data: URIs in the HTML
        if (kind == FileType::Docx) {
            dir = fz_new_tree_archive(ctx, nullptr);
        }
        if (preserveMarkdownBreaks) {
            _doc = fz_open_markdown_with_hardbreaks(ctx, stm, dir);
        } else if (dir) {
            _doc = fz_open_document_with_stream_and_dir(ctx, nameHintZ, stm, dir);
        } else {
            _doc = fz_open_document_with_stream(ctx, nameHintZ, stm);
        }
        // per-document CSS styling (replaces the global fz_set_user_css /
        // fz_set_use_document_css); must be set before fz_layout_document
        fz_style_document(ctx, _doc, usePublisherCss, userCssZ);
        pdfdoc = pdf_specifics(ctx, _doc);
        dx = DpiScale(ldx, layoutDPI);
        dy = DpiScale(ldy, layoutDPI);
        fontDy = DpiScale(lfontDy, layoutDPI);
        ebookLayoutW = dx;
        ebookLayoutH = dy;
        ebookLayoutEm = fontDy;
        fz_layout_document(ctx, _doc, dx, dy, fontDy);
    }
    fz_always(ctx) {
        fz_drop_stream(ctx, stm);
        fz_drop_archive(ctx, dir);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        _doc = nullptr;
    }
    if (!_doc) {
        return false;
    }

    isReflowable = fz_is_document_reflowable(ctx, _doc) != 0;
    if (isReflowable) {
        char format[32] = {};
        fz_try(ctx) {
            fz_lookup_metadata(ctx, _doc, FZ_META_FORMAT, format, sizeof(format));
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
        }
        isHtmlDoc = !str::StartsWith(Str(format), StrL("EPUB"));
    }
    // the CSS styles nothing else: a PDF page is recolored as a bitmap, from white
    ebookPageBg = isReflowable ? themePageBg : kColWhite;

    // EBookUI.FontName only affects reflowable documents, and a name we can't
    // resolve silently renders in the default font. Note it for the UI (#4600).
    // After fz_layout_document, so a font that was used is already cached.
    if (requestedFontName && isReflowable) {
        if (!EbookFontIsAvailable(ctx, requestedFontName)) {
            ebookFontUnavailable = str::Dup(arena, requestedFontName);
            logf("EngineMupdf: ebook font '%s' not found\n", requestedFontName);
        }
    }

    isPasswordProtected = fz_needs_password(ctx, _doc);
    if (!isPasswordProtected) {
        return true;
    }

    if (!pwdUI) {
        return false;
    }

    // TODO: make this work for non-PDF formats?
    u8 digest[16 + 32]{};
    if (pdfdoc) {
        FzStreamFingerprint(ctx, pdfdoc->file, digest);
    }

    bool ok = false;
    bool saveKey = false;
    while (!ok) {
        u8* decryptKey = nullptr;
        if (pdfdoc) {
            decryptKey = pdf_crypt_key(ctx, pdfdoc->crypt);
        }
        Str pwd = pwdUI->GetPassword(FilePath(), digest, decryptKey, &saveKey);
        if (len(pwd) == 0) {
            // password not given or encryption key has been remembered
            ok = saveKey;
            break;
        }

        // MuPDF expects passwords to be UTF-8 encoded
        TempStr pwdA = pwd;
        ok = fz_authenticate_password(ctx, _doc, pwdA.s);
        // according to the spec (1.7 ExtensionLevel 3), the password
        // for crypt revisions 5 and above are in SASLprep normalization
#if OS_WIN
        if (!ok) {
            // TODO: this is only part of SASLprep
            TempStr normalized = NormalizeString(pwd, 5 /* NormalizationKC */);
            pwdA = normalized;
            if (pwdA) {
                ok = fz_authenticate_password(ctx, _doc, pwdA.s);
            }
        }
#endif
        // older Acrobat versions seem to have considered passwords to be in codepage 1252
        // note: such passwords aren't portable when stored as Unicode text
#if OS_WIN
        if (!ok && GetACP() != 1252) {
            TempStr pwd_ansi = pwdA;
            TempWStr pwdCp1252 = strconv::StrCPToWStrTemp(pwd_ansi, 1252);
            pwdA = ToUtf8Temp(pwdCp1252);
            ok = fz_authenticate_password(ctx, _doc, pwdA.s);
        }
#endif
        str::Free(pwd);
    }

    if (pdfdoc && ok && saveKey) {
        memcpy(digest + 16, pdf_crypt_key(ctx, pdfdoc->crypt), 32);
        TempStr hex = str::MemToHexTemp(Str((const char*)digest, dimofi(digest)));
        decryptionKey = str::Dup(arena, hex);
    }
    // TODO: if !ok,
    return ok;
}

// Catalog /PageLayout (facing vs book) and /ViewerPreferences /Direction
// (R2L vs L2R). Direction is a document-stated wish: r2lDeclared keeps a
// remembered manga-mode "off" from silently overriding it (issue #2022).
static PageLayout GetPreferredLayout(fz_context* ctx, fz_document* doc) {
    PageLayout layout(PageLayout::Type::Single);
    pdf_document* pdfdoc = pdf_specifics(ctx, doc);
    if (!pdfdoc) {
        return layout;
    }

    pdf_obj* root = nullptr;
    fz_var(root);
    fz_try(ctx) {
        root = pdf_dict_gets(ctx, pdf_trailer(ctx, pdfdoc), "Root");
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        root = nullptr;
    }
    if (!root) {
        return layout;
    }

    const char* name = nullptr;
    fz_var(name);
    fz_try(ctx) {
        name = pdf_to_name(ctx, pdf_dict_gets(ctx, root, "PageLayout"));
        if (str::EndsWith(Str(name), StrL("Right"))) {
            layout.type = PageLayout::Type::Book;
        } else if (str::StartsWith(Str(name), StrL("Two"))) {
            layout.type = PageLayout::Type::Facing;
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }

    pdf_obj* prefs = nullptr;
    const char* direction = nullptr;
    fz_var(prefs);
    fz_var(direction);
    fz_try(ctx) {
        prefs = pdf_dict_gets(ctx, root, "ViewerPreferences");
        direction = pdf_to_name(ctx, pdf_dict_gets(ctx, prefs, "Direction"));
        if (str::Eq(Str(direction), StrL("R2L"))) {
            layout.r2l = true;
            layout.r2lDeclared = true;
        } else if (str::Eq(Str(direction), StrL("L2R"))) {
            layout.r2lDeclared = true;
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }

    return layout;
}

// reads the four print-related /ViewerPreferences entries from a PDF document.
// returns false for non-PDF engines or when none of the entries are present.
bool GetPdfViewerPrintPrefs(EngineBase* engineBase, PdfViewerPrintPrefs& prefs) {
    EngineMupdf* engine = AsEngineMupdf(engineBase);
    if (!engine || !engine->pdfdoc) {
        return false;
    }
    fz_context* ctx = engine->Ctx();
    if (!ctx) {
        return false;
    }
    pdf_document* pdfdoc = engine->pdfdoc;

    ScopedRecursiveMutex cs(&engine->docLock);

    pdf_obj* vprefs = nullptr;
    fz_var(vprefs);
    fz_try(ctx) {
        pdf_obj* root = pdf_dict_gets(ctx, pdf_trailer(ctx, pdfdoc), "Root");
        vprefs = pdf_dict_gets(ctx, root, "ViewerPreferences");
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        vprefs = nullptr;
    }
    if (!vprefs) {
        return false;
    }

    bool found = false;
    fz_try(ctx) {
        pdf_obj* o = pdf_dict_gets(ctx, vprefs, "PickTrayByPDFSize");
        if (pdf_is_bool(ctx, o)) {
            prefs.hasPickTrayByPdfSize = true;
            prefs.pickTrayByPdfSize = pdf_to_bool(ctx, o) != 0;
            found = true;
        }
        o = pdf_dict_gets(ctx, vprefs, "NumCopies");
        if (pdf_is_int(ctx, o)) {
            prefs.hasNumCopies = true;
            prefs.numCopies = pdf_to_int(ctx, o);
            found = true;
        }
        const char* dup = pdf_to_name(ctx, pdf_dict_gets(ctx, vprefs, "Duplex"));
        if (str::Eq(Str(dup), StrL("Simplex"))) {
            prefs.hasDuplex = true;
            prefs.duplex = PdfDuplexPref::Simplex;
            found = true;
        } else if (str::Eq(Str(dup), StrL("DuplexFlipShortEdge"))) {
            prefs.hasDuplex = true;
            prefs.duplex = PdfDuplexPref::FlipShortEdge;
            found = true;
        } else if (str::Eq(Str(dup), StrL("DuplexFlipLongEdge"))) {
            prefs.hasDuplex = true;
            prefs.duplex = PdfDuplexPref::FlipLongEdge;
            found = true;
        }
        const char* ps = pdf_to_name(ctx, pdf_dict_gets(ctx, vprefs, "PrintScaling"));
        if (str::Eq(Str(ps), StrL("None"))) {
            prefs.hasPrintScaling = true;
            prefs.printScalingNone = true;
            found = true;
        } else if (str::Eq(Str(ps), StrL("AppDefault"))) {
            prefs.hasPrintScaling = true;
            prefs.printScalingNone = false;
            found = true;
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return found;
}

static bool IsLinearizedFile(EngineMupdf* e) {
    if (!e->pdfdoc) {
        return false;
    }
    auto* ctx = e->Ctx();

    ScopedRecursiveMutex scope(&e->docLock);
    int isLinear = 0;
    fz_try(ctx) {
        isLinear = pdf_doc_was_linearized(ctx, e->pdfdoc);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        isLinear = 0;
    }
    return isLinear;
}

// one vector, pageCount full entries: PDF, XPS and single-chapter reflow docs
// Size of each page of a PDF, from its page object.
// rotatedOut, if given, gets the (1-based) pages whose /Rotate changed
static void LoadPdfPageMediaboxes(EngineMupdf* e, const ScopedRecursiveMutex& scope, Vec<int>* rotatedOut = nullptr) {
    RequireLock(scope, &e->docLock);
    auto* ctx = e->Ctx();
    for (int pageNo = 0; pageNo < e->pageCount; pageNo++) {
        pdf_obj* pageref = nullptr;
        fz_rect mbox{};
        fz_matrix page_ctm{};
        int rotate = 0;
        fz_var(pageref);
        fz_var(mbox);
        fz_var(rotate);
        fz_try(ctx) {
            // note: don't pdf_drop_obj() this
            pageref = pdf_lookup_page_obj(ctx, e->pdfdoc, pageNo);
            rotate = pdf_to_int(ctx, pdf_dict_get_inheritable(ctx, pageref, PDF_NAME(Rotate)));
            pdf_page_obj_transform(ctx, pageref, &mbox, &page_ctm);
            mbox = fz_transform_rect(mbox, page_ctm);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            mbox = {};
        }
        if (fz_is_empty_rect(mbox)) {
            logf("cannot find page size for page %d", pageNo);
            mbox.x0 = 0;
            mbox.y0 = 0;
            mbox.x1 = 612;
            mbox.y1 = 792;
        }
        FzPageInfo* pageInfo = (*e->chapterPages[0])[pageNo];
        pageInfo->mediabox = ToRectF(mbox);
        if (pageInfo->pdfRotate != rotate) {
            if (pageInfo->pdfRotate >= 0 && rotatedOut) {
                VecAppend(*rotatedOut, pageNo + 1);
            }
            pageInfo->pdfRotate = rotate;
        }
    }
}

static void LoadPdfPageLabels(EngineMupdf* e, const ScopedRecursiveMutex& scope, bool includeCustom = false) {
    RequireLock(scope, &e->docLock);
    auto* ctx = e->Ctx();
    if (e->pageLabels) {
        e->pageLabels->~StrVec();
        e->pageLabels = nullptr;
    }
    e->hasPageLabels = false;
    pdf_obj* labels = nullptr;
    fz_var(labels);
    fz_try(ctx) {
        labels = pdf_dict_getp(ctx, pdf_trailer(ctx, e->pdfdoc), "Root/PageLabels");
        if (labels) {
            e->pageLabels = BuildPageLabelVec(e->arena, ctx, labels, e->PageCount(), includeCustom);
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        fz_warn(ctx, "Couldn't load page labels");
    }
    if (!e->pageLabels) {
        return;
    }
    e->hasPageLabels = true;
    int maxN = 0;
    int n = len(*e->pageLabels);
    for (int i = 0; i < n; i++) {
        int v = 0;
        if (str::Parse((*e->pageLabels)[i], "%d%$", &v).s && v > maxN) {
            maxN = v;
        }
    }
    e->logicalPageCount = maxN;
}

static void InitChapterPagesFlat(EngineMupdf* e) {
    VecResize(e->chapterPages, 1);
    auto* v = New<Vec<FzPageInfo*>>(e->arena);
    e->chapterPages[0] = v;
    for (int i = 0; i < e->pageCount; i++) {
        auto* pi = New<FzPageInfo>(e->arena);
        pi->loc = {1, i + 1};
        pi->pageNo = i + 1;
        VecAppend(*v, pi);
    }
}

// nCh vectors; chapter 1 gets its real n1 pages, every other chapter gets a
// single placeholder page that LayOutChapter() replaces on demand. Every
// unlaid chapter counts as 1 page, so flat numbering is n1 pages for chapter
// 1, then one more per following chapter -- computed directly (not via
// chapters.PageNoFromLocation()) so creating a placeholder never triggers a
// chapter layout.
static void InitChapterPagesLazy(EngineMupdf* e, int nCh, int n1) {
    VecResize(e->chapterPages, nCh);
    for (int ch = 1; ch <= nCh; ch++) {
        auto* v = New<Vec<FzPageInfo*>>(e->arena);
        e->chapterPages[ch - 1] = v;
        int cnt = (ch == 1) ? n1 : 1;
        for (int p = 1; p <= cnt; p++) {
            auto* pi = New<FzPageInfo>(e->arena);
            pi->loc = {ch, p};
            pi->pageNo = (ch == 1) ? p : (n1 + (ch - 1));
            VecAppend(*v, pi);
        }
    }
}

template <typename Load>
static fz_rect LoadPageBounds(fz_context* ctx, Load load) {
    fz_rect bounds{};
    fz_page* page = nullptr;
    fz_var(page);
    fz_var(bounds);

    fz_try(ctx) {
        page = load();
        bounds = fz_bound_page(ctx, page);
    }
    fz_always(ctx) {
        fz_drop_page(ctx, page);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        bounds = {};
    }
    return bounds;
}

static void FinishNonPDFLoading(EngineMupdf* e) {
    ScopedRecursiveMutex scope(&e->docLock);

    auto* ctx = e->Ctx();
    if (e->isReflowable && e->HasChapters()) {
        // Don't fz_load_chapter_page here: that lays out chapter 1, and the
        // chapter the user is reopening may be a different one. Placeholder
        // until LayOutChapter(); a viewport can make the real page larger.
        float dx = e->ebookLayoutW > 1 ? e->ebookLayoutW : 612;
        float dy = e->ebookLayoutH > 1 ? e->ebookLayoutH : 792;
        RectF mediabox(0, 0, dx, dy);
        e->reflowMediabox = mediabox;
        ForEachPageInfo(e, [mediabox](FzPageInfo* pi) { pi->mediabox = mediabox; });
    } else if (e->isReflowable) {
        // every page of a reflow layout shares one mediabox; load only page
        // {1,1} to learn it instead of fz_load_page-ing (and laying out) every
        // page, which for a chaptered doc would lay out every chapter
        fz_rect mbox = LoadPageBounds(ctx, [ctx, e]() { return fz_load_chapter_page(ctx, e->_doc, 0, 0); });
        if (fz_is_empty_rect(mbox)) {
            fz_warn(ctx, "cannot find page size for reflowable document");
            mbox.x0 = 0;
            mbox.y0 = 0;
            mbox.x1 = 612;
            mbox.y1 = 792;
        }
        RectF mediabox = ToRectF(mbox);
        e->reflowMediabox = mediabox;
        ForEachPageInfo(e, [mediabox](FzPageInfo* pi) { pi->mediabox = mediabox; });
    } else {
        Vec<FzPageInfo*>* v = e->chapterPages[0];
        for (int i = 0; i < e->pageCount; i++) {
            fz_rect mbox = LoadPageBounds(ctx, [ctx, e, i]() { return fz_load_page(ctx, e->_doc, i); });
            if (fz_is_empty_rect(mbox)) {
                fz_warn(ctx, "cannot find page size for page %d", i);
                mbox.x0 = 0;
                mbox.y0 = 0;
                mbox.x1 = 612;
                mbox.y1 = 792;
            }
            FzPageInfo* pageInfo = (*v)[i];
            pageInfo->mediabox = ToRectF(mbox);
        }
    }

    // cheap for epub too: NCX/nav is parsed at open, fz_load_outline() just
    // returns it, no chapter layout involved (verified in epub-doc.c)
    fz_try(ctx) {
        e->outline = fz_load_outline(ctx, e->_doc);
    }
    fz_catch(ctx) {
        // ignore errors from pdf_load_outline()
        // this information is not critical and checking the
        // error might prevent loading some pdfs that would
        // otherwise get displayed
        fz_report_error(ctx);
        fz_warn(ctx, "Couldn't load outline");
    }
    fz_try(ctx) {
        e->attachments = ofd_load_attachments(ctx, e->_doc);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
}

// Resolve an external-file image stream (issue #3731): the PDF's /F entry
// names a file that must sit next to the PDF. Gated by the AllowExternalImages
// setting and restricted to sibling files (no path separators / drive specs)
// for security -- Acrobat denies these by default too.
static fz_buffer* EngineMupdfLoadExternalStream(fz_context* ctx, const char* filespec, void* opaque) {
    if (!AtomicBoolGet(&gAllowExternalImages)) {
        return nullptr;
    }
    EngineMupdf* e = (EngineMupdf*)opaque;
    Str pdfPath = e ? e->FilePath() : Str{};
    Str spec = Str(filespec);
    if (len(pdfPath) == 0 || len(spec) == 0) {
        return nullptr;
    }
    // sibling-only: reject anything with a path separator or drive spec so the
    // PDF can only pull a file from its own directory
    if (str::ContainsCharAny(spec, StrL("/\\:"))) {
        return nullptr;
    }
    TempStr full = path::JoinTemp(path::GetDirTemp(pdfPath), spec);
    if (!file::Exists(full)) {
        return nullptr;
    }
    Str data = file::ReadFile(full);
    if (len(data) == 0) {
        return nullptr;
    }
    fz_buffer* buf = nullptr;
    fz_var(buf);
    fz_try(ctx) {
        buf = fz_new_buffer_from_copied_data(ctx, (u8*)data.s, (size_t)data.len);
    }
    fz_catch(ctx) {
        buf = nullptr;
    }
    str::Free(data);
    return buf;
}

bool EngineMupdf::FinishLoading() {
    auto* ctx = Ctx();
    pdfdoc = pdf_specifics(ctx, _doc);
    if (pdfdoc) {
        // allow loading external-file image streams from next to the PDF (#3731)
        pdf_set_load_external_stream_fn(ctx, pdfdoc, EngineMupdfLoadExternalStream, this);
        // records every change so Undo / Redo can step through them. From here
        // on MuPDF throws on a change made outside an operation, so anything
        // that edits the document goes through EngineMupdfBeginOperation()
        // (MuPDF's own annotation setters begin one themselves).
        fz_try(ctx) {
            pdf_enable_journal(ctx, pdfdoc);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            logf("FinishLoading: pdf_enable_journal() failed\n");
        }
    }

    // only EPUB reports more than one chapter; every other format keeps the
    // single flat fz_count_pages() path and behaves exactly as before
    int nCh = 1;
    fz_try(ctx) {
        nCh = fz_count_chapters(ctx, _doc);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        nCh = 1;
    }
    if (nCh < 1) {
        nCh = 1;
    }

    pageCount = 0;
    fz_var(pageCount);
    bool lazyChapters = nCh > 1;
    if (lazyChapters) {
        // Initialize placeholders; page layout is deferred.
        chapters.Init(nCh);
        SetPageCountFromChapters();
        logf("EngineMupdf::FinishLoading: %d chapters, layout deferred\n", nCh);
    } else {
        fz_try(ctx) {
            // this call might throw the first time
            pageCount = fz_count_pages(ctx, _doc);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            pageCount = 0;
        }
    }
    if (pageCount == 0) {
        fz_warn(ctx, "document has no pages");
        return false;
    }

    preferredLayout = GetPreferredLayout(ctx, _doc);
    // mupdf renders EPUBs but doesn't read the spine's
    // page-progression-direction, so a manga EPUB came out left-to-right
    // (#1264). Read it ourselves.
    if (fz_epub_narration_archive(_doc)) {
        EpubGetSidecarMetadata(FilePath(), epubSidecarProps);
        EpubReadingDirection dir = EpubGetReadingDirection(FilePath());
        preferredLayout.r2lDeclared = dir.declared;
        if (dir.rtl) {
            preferredLayout.r2l = true;
            // right-to-left only shows in a two page spread, so ask for one
            if (preferredLayout.type == PageLayout::Type::Single) {
                preferredLayout.type = PageLayout::Type::Book;
            }
        }
    }
    allowsPrinting = fz_has_permission(ctx, _doc, FZ_PERMISSION_PRINT);
    allowsCopyingText = fz_has_permission(ctx, _doc, FZ_PERMISSION_COPY);
    const fz_permission kPermissions[] = {FZ_PERMISSION_PRINT,    FZ_PERMISSION_COPY,    FZ_PERMISSION_EDIT,
                                          FZ_PERMISSION_ANNOTATE, FZ_PERMISSION_FORM,    FZ_PERMISSION_ACCESSIBILITY,
                                          FZ_PERMISSION_ASSEMBLE, FZ_PERMISSION_PRINT_HQ};
    for (fz_permission p : kPermissions) {
        hasRestrictions |= !fz_has_permission(ctx, _doc, p);
    }

    if (lazyChapters) {
        InitChapterPagesLazy(this, nCh, 1);
    } else {
        InitChapterPagesFlat(this);
    }
    if (!pdfdoc) {
        FinishNonPDFLoading(this);
        return true;
    }

    ScopedRecursiveMutex scope(&docLock);

    LoadPdfPageMediaboxes(this, scope);

    fz_try(ctx) {
        outline = fz_load_outline(ctx, _doc);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        // ignore errors from pdf_load_outline()
        // this information is not critical and checking the
        // error might prevent loading some pdfs that would
        // otherwise get displayed
        logf("Couldn't load outline for '%s'\n", FilePath());
    }

    attachments = PdfLoadAttachments(ctx, pdfdoc, FilePath());
    LoadLayerDefaults(this, scope);

    pdf_obj* origInfo = nullptr;
    fz_var(origInfo);
    fz_try(ctx) {
        // keep a copy of the Info dictionary, as accessing the original
        // isn't thread safe and we don't want to block for this when
        // displaying document properties
        origInfo = PdfInfoFromTrailers(ctx, pdfdoc);

        if (origInfo) {
            pdfInfo = PdfCopyStrDict(ctx, pdfdoc, origInfo);
        }
        if (!pdfInfo) {
            pdfInfo = pdf_new_dict(ctx, pdfdoc, 4);
        }
        PdfFillInfoFromXmp(ctx, pdfdoc, pdfInfo);
        // also remember linearization and tagged states at this point
        if (IsLinearizedFile(this)) {
            pdf_dict_puts_drop(ctx, pdfInfo, "Linearized", PDF_TRUE);
        }
        pdf_obj* trailer = pdf_trailer(ctx, pdfdoc);
        pdf_obj* marked = pdf_dict_getp(ctx, trailer, "Root/MarkInfo/Marked");
        bool isMarked = pdf_to_bool(ctx, marked);
        if (isMarked) {
            pdf_dict_puts_drop(ctx, pdfInfo, "Marked", PDF_TRUE);
        }
        // also remember known output intents (PDF/X, etc.)
        pdf_obj* intents = pdf_dict_getp(ctx, trailer, "Root/OutputIntents");
        if (pdf_is_array(ctx, intents)) {
            int n = pdf_array_len(ctx, intents);
            pdf_obj* list = pdf_new_array(ctx, pdfdoc, n);
            for (int i = 0; i < n; i++) {
                pdf_obj* intent = pdf_dict_gets(ctx, pdf_array_get(ctx, intents, i), "S");
                if (pdf_is_name(ctx, intent) && !pdf_is_indirect(ctx, intent) &&
                    str::StartsWith(Str(pdf_to_name(ctx, intent)), StrL("GTS_PDF"))) {
                    pdf_array_push(ctx, list, intent);
                }
            }
            pdf_dict_puts_drop(ctx, pdfInfo, "OutputIntents", list);
        }
        // also note common unsupported features (such as XFA forms)
        pdf_obj* xfa = pdf_dict_getp(ctx, pdf_trailer(ctx, pdfdoc), "Root/AcroForm/XFA");
        if (pdf_is_array(ctx, xfa)) {
            pdf_dict_puts_drop(ctx, pdfInfo, "Unsupported_XFA", PDF_TRUE);
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        fz_warn(ctx, "Couldn't load document properties");
        pdf_drop_obj(ctx, pdfInfo);
        pdfInfo = nullptr;
    }

    LoadPdfPageLabels(this, scope);

    // enable mupdf's JavaScript engine so form-field calculate / validate /
    // format actions run (e.g. auto-summed totals on a fillable form). mujs is
    // sandboxed to the PDF/form API -- it has no file or network access. Can be
    // turned off with the DisableJavaScript advanced setting.
    // Use the engine's main context (_ctx), not a per-thread clone: MuJS stores
    // the fz_context passed here as its allocator and fz_drop_document() must
    // tear it down with the same context (see ~EngineMupdf).
    if (!AtomicBoolGet(&gDisableFormJavaScript)) {
        fz_try(_ctx) {
            // before pdf_enable_js: it runs the document-level scripts, whose
            // app.alert() etc. would otherwise be dropped
            pdf_set_doc_event_callback(_ctx, pdfdoc, PdfDocEventCallback, nullptr, this);
            pdf_enable_js(_ctx, pdfdoc);
        }
        fz_catch(_ctx) {
            fz_report_error(_ctx);
            fz_warn(_ctx, "Couldn't enable form JavaScript");
        }
    }

    // when Off, skip the detection pass; the manual toggle command runs it
    // lazily if needed (see EngineMupdfToggleCadEnhance)
    if (GetEngineeringDrawingEnhanceMode() != EngineeringDrawingEnhanceMode::Off) {
        RunCadDetection();
    }

    return true;
}

// Paginate one chapter without publishing new flat page numbers.
void EngineMupdf::WarmChapter(int chapter) {
    if (chapters.IsLaidOut(chapter) || chapter < 1) {
        return;
    }
    auto* ctx = Ctx();
    ScopedRecursiveMutex scope(&docLock);
    fz_try(ctx) {
        fz_count_chapter_pages(ctx, _doc, chapter - 1);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
}

static bool RectNear(RectF a, RectF b) {
    auto delta = [](float x, float y) {
        float d = x - y;
        return d < 0 ? -d : d;
    };
    return delta(a.x, b.x) < 1.f && delta(a.y, b.y) < 1.f && delta(a.dx, b.dx) < 1.f && delta(a.dy, b.dy) < 1.f;
}

// Caller holds pagesLock. Fixed-layout viewports are larger than the A5
// placeholder; matching chapters share one box, a different size is per page.
// True when a display model that cached the old size must rebuild.
static bool ApplyChapterMediabox(EngineMupdf* e, const ScopedRecursiveMutex& scope, int chapter, RectF measured) {
    RequireLock(scope, &e->pagesLock);
    if (measured.IsEmpty() || chapter < 1 || chapter > len(e->chapterPages)) {
        return false;
    }
    Vec<FzPageInfo*>* v = e->chapterPages[chapter - 1];
    if (!v) {
        return false;
    }
    RectF previous = len(*v) > 0 ? (*v)[0]->mediabox : RectF{};
    for (FzPageInfo* pi : *v) {
        pi->mediabox = measured;
    }

    int nCh = len(e->chapterPages);
    int had = len(e->chapterBoxMeasured);
    if (had < nCh) {
        VecResize(e->chapterBoxMeasured, nCh);
        for (int i = had; i < nCh; i++) {
            e->chapterBoxMeasured[i] = 0;
        }
    }
    e->chapterBoxMeasured[chapter - 1] = 1;

    if (e->reflowPagesVary) {
        return !RectNear(previous, measured);
    }
    if (RectNear(measured, e->reflowMediabox)) {
        return false;
    }

    for (int i = 0; i < nCh; i++) {
        if (i == chapter - 1 || !e->chapterBoxMeasured[i]) {
            continue;
        }
        Vec<FzPageInfo*>* other = e->chapterPages[i];
        if (!other || len(*other) < 1) {
            continue;
        }
        if (!RectNear((*other)[0]->mediabox, measured)) {
            e->reflowPagesVary = true;
            return true;
        }
    }

    // This is the book's page size until some chapter measures otherwise.
    RectF old = e->reflowMediabox;
    e->reflowMediabox = measured;
    for (int i = 0; i < nCh; i++) {
        if (e->chapterBoxMeasured[i]) {
            continue;
        }
        Vec<FzPageInfo*>* other = e->chapterPages[i];
        if (!other) {
            continue;
        }
        for (FzPageInfo* pi : *other) {
            if (pi->mediabox.IsEmpty() || RectNear(pi->mediabox, old)) {
                pi->mediabox = measured;
            }
        }
    }
    return !RectNear(old, measured);
}

// Lays out one EPUB chapter on demand; single-chapter docs are laid out at
// FinishLoading. IsLaidOut() makes repeat/racing calls and a post-reset
// re-layout idempotent, trusting the freshly counted page total each time.
int EngineMupdf::LayOutChapter(int chapter) {
    if (chapters.IsLaidOut(chapter)) {
        return chapters.PageCount(chapter);
    }
    // Captured before the count. ApplyReflowThemeCss resets under pagesLock,
    // so a count started against the previous layout is dropped below.
    int epoch = chapters.Epoch();

    auto* ctx = Ctx();
    int n = 1;
    fz_rect bound = fz_empty_rect;
    {
        ScopedRecursiveMutex docScope(&docLock);
        fz_page* page = nullptr;
        fz_var(n);
        fz_var(page);
        fz_var(bound);
        fz_try(ctx) {
            n = fz_count_chapter_pages(ctx, _doc, chapter - 1);
            if (n >= 1) {
                // Every page of one HTML chapter shares html->page_w/h.
                page = fz_load_chapter_page(ctx, _doc, chapter - 1, 0);
                bound = fz_bound_page(ctx, page);
            }
        }
        fz_always(ctx) {
            fz_drop_page(ctx, page);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            n = 1;
            bound = fz_empty_rect;
        }
    }
    if (n < 1) {
        n = 1;
    }
    RectF measured = fz_is_empty_rect(bound) ? RectF{} : ToRectF(bound);

    bool staleBox = false;
    {
        ScopedRecursiveMutex pagesScope(&pagesLock);
        if (chapters.Epoch() != epoch) {
            return chapters.PageCount(chapter);
        }
        if (chapter >= 1 && chapter <= len(chapterPages)) {
            Vec<FzPageInfo*>* v = chapterPages[chapter - 1];
            RectF mbox = len(*v) > 0 ? (*v)[0]->mediabox : RectF{};
            while (len(*v) < n) {
                int p = len(*v) + 1;
                auto* pi = New<FzPageInfo>(arena);
                pi->loc = {chapter, p};
                pi->pageNo = chapters.PageNoFromLocation(pi->loc);
                pi->mediabox = mbox;
                VecAppend(*v, pi);
            }
            // stale tail from before a re-pagination that shrank this chapter
            while (len(*v) > n) {
                FzPageInfo* pi = (*v)[len(*v) - 1];
                FreePageInfo(ctx, pi);
                pi->~FzPageInfo();
                VecRemoveLast(*v);
            }
            staleBox = ApplyChapterMediabox(this, pagesScope, chapter, measured);
        }
    }
    if (staleBox) {
        chapters.BumpGeneration();
    }

    chapters.SetPageCount(chapter, n);
    SetPageCountFromChapters();

    logf("EngineMupdf::LayOutChapter: chapter %d -> %d pages\n", chapter, n);
    return n;
}

static NO_INLINE IPageDestination* DestFromAttachment(EngineMupdf* engine, fz_outline* outline) {
    PageDestination* dest = New<PageDestination>(engine->arena);
    dest->kind = kindDestinationAttachment;
    dest->name = str::Dup(Str(outline->title));
    Str title = outline->title ? Str(outline->title) : StrL("");
    TempStr nameHex = str::MemToHexTemp(title);
    dest->value = str::Dup(fmt("%s:%d:attachname=%s", engine->FilePath(), outline->page.page, nameHex));
    dest->attachmentNo = outline->page.page;
    return dest;
}

static bool HasAlnumW(const WStr& ws) {
    for (int i = 0; i < ws.len; i++) {
        if (IsAlNumW(ws.s[i])) {
            return true;
        }
    }
    return false;
}

TocItem* EngineMupdf::BuildTocTree(TocItem* parent, fz_outline* outline, int& idCounter, bool isAttachment, int depth) {
    if (depth >= 64) {
        return nullptr;
    }
    TocItem* root = nullptr;
    TocItem* curr = nullptr;
    int siblingNo = 0;

    while (outline) {
        siblingNo++;
        TempStr name;
        TempWStr nameW;
        if (outline->title) {
            // must convert to Unicode because PdfCleanString() doesn't work on utf8
            nameW = ToWStrTemp(Str(outline->title));
            PdfCleanStringInPlace(nameW);
            name = ToUtf8Temp(nameW);
        }
        if (!HasAlnumW(nameW)) {
            // a label with no letter or digit (e.g. " . " in some epubs) tells
            // the user nothing; number the item among its siblings instead
            // (engines have no translations, so a bare number)
            name = fmt("%d", siblingNo);
        }

        // for a chaptered doc, dest resolves only the chapter here (cheap);
        // pageNo stays -1 until ResolveDest() runs the full resolve on click
        IPageDestination* dest = nullptr;
        if (isAttachment) {
            dest = DestFromAttachment(this, outline);
        } else {
            dest = NewPageDestinationMupdf(this, nullptr, outline, arena);
        }
        TocItem* item = NewTocItemWithDestination(arena, parent, name, dest);
        item->isOpenDefault = outline->is_open;
        item->id = ++idCounter;
        // style (bold / italic / color) is filled in by ApplyOutlineStyles()
        item->fontFlags = 0;
        item->pageNo = dest ? dest->pageNo : -1;
        item->loc = dest ? dest->loc : kInvalidLocation;
        ReportIf(!isAttachment && !item->PageNumbersMatch());

        if (outline->down) {
            item->child = BuildTocTree(item, outline->down, idCounter, isAttachment, depth + 1);
        }

        if (!root) {
            root = item;
            curr = item;
        } else {
            ReportIf(!curr);
            if (curr) {
                curr->next = item;
            }
            curr = item;
        }

        outline = outline->next;
    }

    return root;
}

// Outline entries can ask for a color (/C) and for bold / italic (/F), and
// SumatraPDF draws the bookmarks tree with them. fz_load_outline() throws that
// away: converting the outline iterator into fz_outline nodes copies the title,
// the uri and is_open but not flags / r / g / b, so every entry comes out
// unstyled (regression since we moved to that mupdf API, issue #3560). Walking
// the iterator ourselves gets them back; it visits entries in exactly the order
// fz_load_outline() builds them (item, its children, then the next sibling), so
// the styles line up with the TocItems built from the same outline.
static void ApplyOutlineStyles(fz_context* ctx, fz_outline_iterator* iter, TocItem* item) {
    while (item) {
        fz_outline_item* it = fz_outline_iterator_item(ctx, iter);
        if (!it) {
            return;
        }
        // our kFontBit* are the /F bit numbers (kFontBitItalic is bit 1 of /F,
        // kFontBitBold is bit 2) and mupdf keeps /F as-is, so the low two bits
        // carry over directly. Don't go by fz_outline's FZ_OUTLINE_FLAG_*
        // names, they have bold and italic the other way round from the spec
        item->fontFlags = it->flags & 3;
        // the pdf outline iterator scales /C to 0..255. No /C leaves it at 0,
        // so black means "no color of its own", which is what we want anyway:
        // an explicitly black entry would be invisible in a dark theme and is
        // better drawn in the theme's text color
        u8 r = (u8)it->r, g = (u8)it->g, b = (u8)it->b;
        if (r || g || b) {
            item->color = MkRgb(r, g, b);
        }

        int res = fz_outline_iterator_down(ctx, iter);
        if (res == 0 && item->child) {
            ApplyOutlineStyles(ctx, iter, item->child);
        }
        if (res >= 0) {
            fz_outline_iterator_up(ctx, iter);
        }
        if (fz_outline_iterator_next(ctx, iter) != 0) {
            return;
        }
        item = item->next;
    }
}

static void ApplyOutlineStyles(fz_context* ctx, fz_document* doc, TocItem* first) {
    if (!doc || !first) {
        return;
    }
    fz_outline_iterator* iter = nullptr;
    fz_try(ctx) {
        iter = fz_new_outline_iterator(ctx, doc);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        iter = nullptr;
    }
    if (!iter) {
        return;
    }
    fz_try(ctx) {
        ApplyOutlineStyles(ctx, iter, first);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    fz_drop_outline_iterator(ctx, iter);
}

static void AppendTocChild(TocItem* parent, TocItem* item) {
    item->parent = parent;
    item->next = nullptr;
    if (!parent->child) {
        parent->child = item;
        return;
    }
    TocItem* p = parent->child;
    while (p->next) {
        p = p->next;
    }
    p->next = item;
}

// Numbered heading prefix as in academic papers: "I.", "II.A.", "1.2."
// (sioyek is_string_titlish). Match must start at the beginning of the title.
static int HeadingNumberPrefixLen(Str s) {
    int n = len(s);
    int i = 0;
    bool any = false;
    while (i < n) {
        int start = i;
        while (i < n) {
            char c = s.s[i];
            if ((c >= '0' && c <= '9') || c == 'I' || c == 'V' || c == 'X' || c == 'C') {
                i++;
            } else {
                break;
            }
        }
        if (i == start || i >= n || s.s[i] != '.') {
            break;
        }
        i++;
        any = true;
    }
    if (!any) {
        return 0;
    }
    return i;
}

static bool IsHeadingTitle(Str s) {
    int n = len(s);
    if (n < 6 || n > 160) {
        return false;
    }
    int prefix = HeadingNumberPrefixLen(s);
    if (prefix <= 0) {
        return false;
    }
    int i = prefix;
    while (i < n && s.s[i] == ' ') {
        i++;
    }
    if (i >= n) {
        return false;
    }
    unsigned char c = (unsigned char)s.s[i];
    return c < 'a' || c > 'z';
}

// sioyek is_title_parent_of: walk until the parent hits a space. Same title if
// the child hits a space there too (running headers). Else the parent owns
// numbered children such as "II." → "II.A.".
static bool HeadingIsParentOf(Str parent, Str child, bool* sameOut) {
    *sameOut = false;
    int n = std::min(len(parent), len(child));
    for (int i = 0; i < n; i++) {
        if (parent.s[i] == ' ') {
            if (child.s[i] == ' ') {
                *sameOut = true;
                return false;
            }
            return true;
        }
        if (child.s[i] != parent.s[i]) {
            return false;
        }
    }
    return true;
}

static void AppendHeadingLineText(fz_stext_line* line, str::Builder& b) {
    for (fz_stext_char* c = line->first_char; c; c = c->next) {
        int rune = c->c;
        if (rune <= 0 || rune == 0xFFFD) {
            continue;
        }
        bool isWs = rune > 0 && rune <= 0x7f && str::IsWs((char)rune);
        if (isWs) {
            if (len(b) == 0 || b.LastChar() == ' ') {
                continue;
            }
            b.AppendChar(' ');
            continue;
        }
        if (rune < 32) {
            continue;
        }
        char buf[4];
        int n = fz_runetochar(buf, rune);
        if (n > 0) {
            b.Append(Str(buf, n));
        }
    }
}

static constexpr int kMaxGeneratedTocEntries = 400;

// When the PDF has no outline, build one from numbered headings (issue #5724),
// same heuristic as sioyek: a short line starting with "I." / "1.2." / "II.A.".
static TocItem* GenerateTocFromHeadings(EngineMupdf* e, int& idCounter) {
    if (!e || !e->_doc || e->pageCount <= 0) {
        return nullptr;
    }
    auto* ctx = e->Ctx();
    if (!ctx) {
        return nullptr;
    }

    Vec<TocItem*> stack;
    TocItem* first = nullptr;
    TocItem* lastTop = nullptr;
    int nAdded = 0;
    fz_stext_options opts = NewTextPageOptions();

    auto addNode = [&](TocItem* node) {
        bool same = false;
        while (len(stack) > 0 && !HeadingIsParentOf(stack[len(stack) - 1]->title, node->title, &same) && !same) {
            VecRemoveLast(stack);
        }
        if (same) {
            FreeTocItemRec(e->arena, node);
            return;
        }
        nAdded++;
        if (len(stack) == 0) {
            node->parent = nullptr;
            if (lastTop) {
                lastTop->next = node;
            } else {
                first = node;
            }
            lastTop = node;
        } else {
            AppendTocChild(stack[len(stack) - 1], node);
        }
        VecAppend(stack, node);
    };

    auto walkBlocks = [&](auto& self, fz_stext_block* block, int pageNo) -> void {
        while (block && nAdded < kMaxGeneratedTocEntries) {
            if (block->type == FZ_STEXT_BLOCK_STRUCT && block->u.s.down) {
                self(self, block->u.s.down->first_block, pageNo);
            } else if (block->type == FZ_STEXT_BLOCK_TEXT) {
                for (fz_stext_line* line = block->u.t.first_line; line && nAdded < kMaxGeneratedTocEntries;
                     line = line->next) {
                    str::Builder b;
                    AppendHeadingLineText(line, b);
                    Str title = b.TakeStr();
                    str::TrimWSInPlace(title, str::TrimOpt::Both);
                    if (IsHeadingTitle(title)) {
                        IPageDestination* dest = NewSimpleDest(e->arena, pageNo, RectF{0, line->bbox.y0, 0, 0}, 0, {});
                        TocItem* item = NewTocItemWithDestination(e->arena, nullptr, title, dest);
                        item->pageNo = pageNo;
                        item->id = ++idCounter;
                        item->isOpenDefault = true;
                        addNode(item);
                    }
                    str::Free(title);
                }
            }
            block = block->next;
        }
    };

    TimeStamp t0 = TimeGet();
    for (int i = 0; i < e->pageCount && nAdded < kMaxGeneratedTocEntries; i++) {
        if (AtomicIntGet(&e->headingTocCancel)) {
            break;
        }
        fz_page* page = nullptr;
        fz_stext_page* stext = nullptr;
        fz_var(page);
        fz_var(stext);
        // Take locks per page so a render thread can run between pages. Holding
        // them for the whole document blocked the first page while every page
        // was extracted (annot-stress-99.pdf).
        ScopedRecursiveMutex csPages(&e->pagesLock);
        ScopedMutex csRender(&e->renderLock);
        ScopedRecursiveMutex csDoc(&e->docLock);
        fz_try(ctx) {
            page = fz_load_page(ctx, e->_doc, i);
            stext = fz_new_stext_page_from_page(ctx, page, &opts);
        }
        fz_always(ctx) {
            fz_drop_page(ctx, page);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            stext = nullptr;
        }
        if (stext) {
            walkBlocks(walkBlocks, stext->first_block, i + 1);
            fz_drop_stext_page(ctx, stext);
        }
    }
    if (AtomicIntGet(&e->headingTocCancel)) {
        FreeTocItemRec(e->arena, first);
        return nullptr;
    }
    logf("GenerateTocFromHeadings: %d pages, %d entries, %.1f ms\n", e->pageCount, nAdded, TimeSinceInMs(t0));
    return first;
}

// Swap in a heading-generated tree (plus attachments). Returns the previous
// tree so the caller can TocChanged() before deleting it.
static TocTree* ReplaceTocWithHeadings(EngineMupdf* e, TocItem* headings, int idCounter) {
    if (!e || !headings) {
        return nullptr;
    }
    ScopedRecursiveMutex cs(&e->docLock);
    TocTree* old = e->tocTree;
    e->tocTree = nullptr;
    TocItem* root = headings;
    if (e->attachments) {
        TocItem* att = e->BuildTocTree(nullptr, e->attachments, idCounter, true, 0);
        if (root) {
            root->AddSiblingAtEnd(att);
        } else {
            root = att;
        }
    }
    if (!root) {
        return old;
    }
    TocItem* realRoot = AllocTocItem(e->arena, {}, 0);
    realRoot->child = root;
    e->tocTree = AllocTocTree(e->arena, realRoot);
    return old;
}

static void HeadingTocBuildFinished(EngineMupdf* e) {
    TocItem* headings = e->pendingHeadingToc;
    e->pendingHeadingToc = nullptr;
    int idCounter = e->pendingHeadingTocIdCounter;
    TocTree* old = nullptr;
    if (!AtomicIntGet(&e->headingTocCancel) && headings) {
        old = ReplaceTocWithHeadings(e, headings, idCounter);
    } else {
        FreeTocItemRec(e->arena, headings);
    }
    e->headingTocDone = true;
    Func0 cb = e->headingTocDoneCb;
    cb.Call();
    DestroyTocTree(old);
    AtomicIntDec(&gDangerousThreadCount);
    e->Release();
}

// The headings of an EPUB's chapters as an outline: an <h3> after an <h1> nests
// under it, even with no <h2> between them
static fz_outline* EpubHeadingsToOutline(fz_context* ctx, EbookToc& toc) {
    struct Open {
        fz_outline* node;
        int level;
    };
    Vec<Open> stack;
    fz_outline* root = nullptr;
    fz_outline* lastTop = nullptr;
    fz_try(ctx) {
        for (EbookTocItem& item : toc.items) {
            while (len(stack) > 0 && VecLast(stack).level >= item.level) {
                VecRemoveLast(stack);
            }
            fz_outline* node = fz_new_outline(ctx);
            if (len(stack) == 0) {
                if (lastTop) {
                    lastTop->next = node;
                } else {
                    root = node;
                }
                lastTop = node;
            } else {
                fz_outline** tail = &VecLast(stack).node->down;
                while (*tail) {
                    tail = &(*tail)->next;
                }
                *tail = node;
            }
            node->title = fz_strdup(ctx, CStrTemp(item.name));
            node->uri = fz_strdup(ctx, CStrTemp(item.url));
            node->is_open = 1;
            node->page = fz_make_location(-1, -1);
            VecAppend(stack, Open{node, item.level});
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return root;
}

// An EPUB without a table of contents gets one from its chapters' headings.
// It becomes the document's outline, so its items resolve like a nav
// document's. nullptr if the book has no headings or it was cancelled.
static TocItem* GenerateEpubTocFromHeadings(EngineMupdf* e, int& idCounter) {
    auto t0 = TimeGet();
    EbookToc toc;
    if (!EpubParseHeadingToc(e->FilePath(), toc, kMaxGeneratedTocEntries, &e->headingTocCancel)) {
        return nullptr;
    }
    fz_context* ctx = e->Ctx();
    ScopedRecursiveMutex cs(&e->docLock);
    if (e->outline || AtomicIntGet(&e->headingTocCancel)) {
        return nullptr;
    }
    e->outline = EpubHeadingsToOutline(ctx, toc);
    if (!e->outline) {
        return nullptr;
    }
    TocItem* headings = e->BuildTocTree(nullptr, e->outline, idCounter, false, 0);
    logf("GenerateEpubTocFromHeadings: %d entries, %.1f ms\n", len(toc.items), TimeSinceInMs(t0));
    return headings;
}

static void HeadingTocBuildThread(EngineMupdf* e) {
    int idCounter = 0;
    TocItem* headings =
        EngineMupdfIsEpub(e) ? GenerateEpubTocFromHeadings(e, idCounter) : GenerateTocFromHeadings(e, idCounter);
    e->ReleaseTextExtractionThreadContext();
    if (AtomicIntGet(&e->headingTocCancel)) {
        FreeTocItemRec(e->arena, headings);
        AtomicIntDec(&gDangerousThreadCount);
        e->Release();
        return;
    }
    e->pendingHeadingToc = headings;
    e->pendingHeadingTocIdCounter = idCounter;
    auto fn = MkFunc0(HeadingTocBuildFinished, e);
    uitask::Post(fn, "HeadingTocBuildFinished");
}

bool EngineMupdf::HasToc() {
    if (tocTree) {
        return true;
    }
    return outline != nullptr || attachments != nullptr;
}

bool EngineMupdf::HeadingTocPending() const {
    return headingTocStarted && !headingTocDone;
}

// Kick off heading extraction on a background thread. DisplayModel starts this
// after load so HasToc()/GetToc() on the UI thread stay cheap (issue #5724
// still fills the sidebar when the scan finishes). Skipped for a chaptered doc:
// it walks every page with fz_load_page(), which would lay out every chapter.
// An EPUB is the exception: its headings come from its chapter files, which are
// parsed, not laid out.
void EngineMupdf::StartHeadingTocIfNeeded() {
    if (outline) {
        return;
    }
    if (HasChapters() && !EngineMupdfIsEpub(this)) {
        headingTocDone = true;
        return;
    }
    {
        ScopedRecursiveMutex cs(&docLock);
        if (headingTocStarted) {
            return;
        }
        headingTocStarted = true;
    }
    AddRef();
    AtomicIntInc(&gDangerousThreadCount);
    auto fn = MkFunc0(HeadingTocBuildThread, this);
    ThreadHandle th = StartThread(fn, StrL("HeadingToc"));
    if (!th) {
        AtomicIntDec(&gDangerousThreadCount);
        Release();
        headingTocDone = true;
        return;
    }
    SafeCloseThreadHandle(&th);
}

TocTree* EngineMupdf::GetToc() {
    if (tocTree) {
        return tocTree;
    }
    // No DisplayModel (tests, -dump): generate headings now. The UI path starts
    // StartHeadingTocIfNeeded() instead so opening a long document does not
    // freeze the message loop. Skipped for a chaptered doc (see StartHeadingTocIfNeeded).
    bool epub = EngineMupdfIsEpub(this);
    if (AtomicBoolGet(&gAutoHeadingToc) && !outline && !headingTocStarted && (!HasChapters() || epub)) {
        headingTocStarted = true;
        int idCounter = 0;
        TocItem* headings =
            epub ? GenerateEpubTocFromHeadings(this, idCounter) : GenerateTocFromHeadings(this, idCounter);
        ReplaceTocWithHeadings(this, headings, idCounter);
        headingTocDone = true;
    }
    return BuildToc();
}

TocTree* EngineMupdf::BuildToc() {
    int idCounter = 0;

    ScopedRecursiveMutex cs(&docLock);
    if (tocTree) {
        return tocTree;
    }

    TocItem* root = nullptr;
    TocItem* att = nullptr;
    if (outline) {
        root = BuildTocTree(nullptr, outline, idCounter, false, 0);
        ApplyOutlineStyles(Ctx(), _doc, root);
    }
    if (attachments) {
        att = BuildTocTree(nullptr, attachments, idCounter, true, 0);
        if (root) {
            root->AddSiblingAtEnd(att);
        } else {
            root = att;
        }
    }
    if (!root) {
        return nullptr;
    }
    TocItem* realRoot = AllocTocItem(arena, {}, 0);
    realRoot->child = root;
    tocTree = AllocTocTree(arena, realRoot);
    return tocTree;
}

static bool FindPdfBookmarkPath(fz_outline* first, int id, int& ordinal, Vec<int>& path, int depth,
                                fz_outline** found = nullptr) {
    if (depth >= 64) {
        return false;
    }
    int index = 0;
    for (auto* item = first; item; item = item->next, index++) {
        VecAppend(path, index);
        if (++ordinal == id) {
            if (found) {
                *found = item;
            }
            return true;
        }
        if (FindPdfBookmarkPath(item->down, id, ordinal, path, depth + 1, found)) {
            return true;
        }
        VecRemoveLast(path);
    }
    return false;
}

bool EngineCanEditBookmark(EngineBase* engine, int id, PdfBookmarkEdit edit) {
    if (!EngineMupdfIsPdf(engine)) {
        return false;
    }
    if (edit == PdfBookmarkEdit::Add) {
        return true;
    }
    if (id <= 0) {
        return false;
    }
    auto* e = AsEngineMupdf(engine);
    ScopedRecursiveMutex scope(&e->docLock);
    int ordinal = 0;
    Vec<int> path;
    fz_outline* item = nullptr;
    if (!FindPdfBookmarkPath(e->outline, id, ordinal, path, 0, &item)) {
        return false;
    }
    if (edit == PdfBookmarkEdit::MoveUp) {
        return VecLast(path) > 0;
    }
    if (edit == PdfBookmarkEdit::MoveDown) {
        return item->next != nullptr;
    }
    if (edit == PdfBookmarkEdit::Indent) {
        // under the bookmark before it
        return VecLast(path) > 0;
    }
    if (edit == PdfBookmarkEdit::Outdent) {
        return len(path) > 1;
    }
    return true;
}

static pdf_obj* PdfBookmarkAt(fz_context* ctx, pdf_document* doc, const Vec<int>& path) {
    auto* node = pdf_dict_getp(ctx, pdf_trailer(ctx, doc), "Root/Outlines");
    for (int index : path) {
        node = pdf_dict_get(ctx, node, PDF_NAME(First));
        for (int i = 0; i < index && node; i++) {
            node = pdf_dict_get(ctx, node, PDF_NAME(Next));
        }
    }
    return node;
}

static void SetBookmarkLink(fz_context* ctx, pdf_obj* obj, pdf_obj* key, pdf_obj* target) {
    if (target) {
        pdf_dict_put(ctx, obj, key, target);
    } else {
        pdf_dict_del(ctx, obj, key);
    }
}

static bool SwapPdfBookmarks(fz_context* ctx, pdf_obj* first, pdf_obj* second) {
    if (!first || !second) {
        return false;
    }
    auto* parent = pdf_dict_get(ctx, first, PDF_NAME(Parent));
    if (!parent || pdf_to_num(ctx, parent) != pdf_to_num(ctx, pdf_dict_get(ctx, second, PDF_NAME(Parent)))) {
        return false;
    }
    auto* before = pdf_dict_get(ctx, first, PDF_NAME(Prev));
    auto* after = pdf_dict_get(ctx, second, PDF_NAME(Next));
    pdf_obj* keep[] = {first, second, before, after, parent};
    for (auto* obj : keep) {
        pdf_keep_obj(ctx, obj);
    }
    fz_try(ctx) {
        pdf_dict_put(ctx, before ? before : parent, before ? PDF_NAME(Next) : PDF_NAME(First), second);
        pdf_dict_put(ctx, after ? after : parent, after ? PDF_NAME(Prev) : PDF_NAME(Last), first);
        SetBookmarkLink(ctx, second, PDF_NAME(Prev), before);
        SetBookmarkLink(ctx, first, PDF_NAME(Next), after);
        pdf_dict_put(ctx, second, PDF_NAME(Next), first);
        pdf_dict_put(ctx, first, PDF_NAME(Prev), second);
    }
    fz_always(ctx) {
        for (auto* obj : keep) {
            pdf_drop_obj(ctx, obj);
        }
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
    return true;
}

// takes obj out of its parent's list of children; it keeps its own children
static void UnlinkPdfBookmark(fz_context* ctx, pdf_obj* obj) {
    pdf_obj* parent = pdf_dict_get(ctx, obj, PDF_NAME(Parent));
    pdf_obj* prev = pdf_dict_get(ctx, obj, PDF_NAME(Prev));
    pdf_obj* next = pdf_dict_get(ctx, obj, PDF_NAME(Next));
    SetBookmarkLink(ctx, prev ? prev : parent, prev ? PDF_NAME(Next) : PDF_NAME(First), next);
    SetBookmarkLink(ctx, next ? next : parent, next ? PDF_NAME(Prev) : PDF_NAME(Last), prev);
    pdf_dict_del(ctx, obj, PDF_NAME(Prev));
    pdf_dict_del(ctx, obj, PDF_NAME(Next));
}

static void AppendPdfBookmarkChild(fz_context* ctx, pdf_obj* parent, pdf_obj* obj) {
    pdf_obj* last = pdf_dict_get(ctx, parent, PDF_NAME(Last));
    pdf_dict_put(ctx, obj, PDF_NAME(Parent), parent);
    if (last) {
        pdf_dict_put(ctx, last, PDF_NAME(Next), obj);
        pdf_dict_put(ctx, obj, PDF_NAME(Prev), last);
    } else {
        pdf_dict_put(ctx, parent, PDF_NAME(First), obj);
    }
    pdf_dict_put(ctx, parent, PDF_NAME(Last), obj);
}

static void InsertPdfBookmarkAfter(fz_context* ctx, pdf_obj* sibling, pdf_obj* obj) {
    pdf_obj* parent = pdf_dict_get(ctx, sibling, PDF_NAME(Parent));
    pdf_obj* next = pdf_dict_get(ctx, sibling, PDF_NAME(Next));
    pdf_dict_put(ctx, obj, PDF_NAME(Parent), parent);
    pdf_dict_put(ctx, obj, PDF_NAME(Prev), sibling);
    SetBookmarkLink(ctx, obj, PDF_NAME(Next), next);
    pdf_dict_put(ctx, sibling, PDF_NAME(Next), obj);
    pdf_dict_put(ctx, next ? next : parent, next ? PDF_NAME(Prev) : PDF_NAME(Last), obj);
}

// Sets /Count of node and its descendants after bookmarks moved: an open item
// counts its visible descendants, a closed one (negative /Count) them negated.
// Returns how many descendants show when node is open
static int FixPdfBookmarkCounts(fz_context* ctx, pdf_obj* node, bool isRoot, int depth) {
    int visible = 0;
    int n = 0;
    for (pdf_obj* c = pdf_dict_get(ctx, node, PDF_NAME(First)); c && depth < 64 && n < 100000;
         c = pdf_dict_get(ctx, c, PDF_NAME(Next)), n++) {
        int below = FixPdfBookmarkCounts(ctx, c, false, depth + 1);
        bool open = pdf_dict_get_int(ctx, c, PDF_NAME(Count)) >= 0;
        visible += 1 + (open ? below : 0);
    }
    if (isRoot) {
        pdf_dict_put_int(ctx, node, PDF_NAME(Count), visible);
    } else if (visible == 0) {
        pdf_dict_del(ctx, node, PDF_NAME(Count));
    } else {
        bool closed = pdf_dict_get_int(ctx, node, PDF_NAME(Count)) < 0;
        pdf_dict_put_int(ctx, node, PDF_NAME(Count), closed ? -visible : visible);
    }
    return visible;
}

// Indent: obj becomes the last child of the bookmark before it. Outdent: it
// goes after its parent, one level up; the bookmarks after it stay where they are
static bool MovePdfBookmark(fz_context* ctx, pdf_document* doc, pdf_obj* obj, pdf_obj* target, PdfBookmarkEdit edit) {
    pdf_obj* root = pdf_dict_getp(ctx, pdf_trailer(ctx, doc), "Root/Outlines");
    pdf_obj* parent = pdf_dict_get(ctx, obj, PDF_NAME(Parent));
    if (edit == PdfBookmarkEdit::Indent) {
        target = pdf_dict_get(ctx, obj, PDF_NAME(Prev));
        edit = PdfBookmarkEdit::MoveInto;
    } else if (edit == PdfBookmarkEdit::Outdent) {
        target = parent;
        edit = PdfBookmarkEdit::MoveAfter;
    }
    if (!root || !parent || !target || !pdf_dict_get(ctx, target, PDF_NAME(Parent))) {
        return false;
    }
    if ((edit == PdfBookmarkEdit::MoveBefore && !pdf_objcmp(ctx, pdf_dict_get(ctx, obj, PDF_NAME(Next)), target)) ||
        (edit == PdfBookmarkEdit::MoveAfter && !pdf_objcmp(ctx, pdf_dict_get(ctx, obj, PDF_NAME(Prev)), target)) ||
        (edit == PdfBookmarkEdit::MoveInto && !pdf_objcmp(ctx, pdf_dict_get(ctx, target, PDF_NAME(Last)), obj))) {
        return false;
    }
    pdf_keep_obj(ctx, obj);
    pdf_keep_obj(ctx, target);
    fz_try(ctx) {
        UnlinkPdfBookmark(ctx, obj);
        if (edit == PdfBookmarkEdit::MoveInto) {
            AppendPdfBookmarkChild(ctx, target, obj);
            // open the new parent, so the moved bookmark stays in view
            int count = pdf_dict_get_int(ctx, target, PDF_NAME(Count));
            if (count < 0) {
                pdf_dict_put_int(ctx, target, PDF_NAME(Count), -count);
            }
        } else if (edit == PdfBookmarkEdit::MoveBefore) {
            auto* p = pdf_dict_get(ctx, target, PDF_NAME(Parent));
            auto* prev = pdf_dict_get(ctx, target, PDF_NAME(Prev));
            pdf_dict_put(ctx, obj, PDF_NAME(Parent), p);
            SetBookmarkLink(ctx, obj, PDF_NAME(Prev), prev);
            pdf_dict_put(ctx, obj, PDF_NAME(Next), target);
            pdf_dict_put(ctx, prev ? prev : p, prev ? PDF_NAME(Next) : PDF_NAME(First), obj);
            pdf_dict_put(ctx, target, PDF_NAME(Prev), obj);
        } else {
            InsertPdfBookmarkAfter(ctx, target, obj);
        }
        FixPdfBookmarkCounts(ctx, root, true, 0);
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, target);
        pdf_drop_obj(ctx, obj);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
    return true;
}

static void SelectPdfBookmark(fz_context* ctx, fz_outline_iterator* iter, const Vec<int>& path) {
    for (int depth = 0; depth < len(path); depth++) {
        if (depth > 0 && fz_outline_iterator_down(ctx, iter) != 0) {
            fz_throw(ctx, FZ_ERROR_ARGUMENT, "invalid bookmark path");
        }
        for (int i = 0; i < path[depth]; i++) {
            if (fz_outline_iterator_next(ctx, iter) != 0) {
                fz_throw(ctx, FZ_ERROR_ARGUMENT, "invalid bookmark path");
            }
        }
    }
}

// "#page=3&zoom=nan,72,400": mupdf makes that a [page /XYZ left top null]
// in PDF user space (y up, /Rotate undone); null zoom keeps the reader's.
// An unset coordinate is null too (#6678)
static TempStr PdfBookmarkUriTemp(int pageNo, PointF pos) {
    TempStr x = pos.x >= 0 ? fmt("%g", pos.x) : str::DupTemp(StrL("nan"));
    TempStr y = pos.y >= 0 ? fmt("%g", pos.y) : str::DupTemp(StrL("nan"));
    return fmt("#page=%d&zoom=nan,%s,%s", pageNo, x, y);
}

static bool ApplyPdfBookmarkEdit(fz_context* ctx, EngineMupdf* e, fz_outline_iterator* iter, const Vec<int>& path,
                                 PdfBookmarkEdit edit, Str title, int pageNo, PointF pos) {
    auto* doc = e->pdfdoc;
    if (edit == PdfBookmarkEdit::Add || edit == PdfBookmarkEdit::AddChild || edit == PdfBookmarkEdit::Delete) {
        SelectPdfBookmark(ctx, iter, path);
        if (edit == PdfBookmarkEdit::Delete) {
            return fz_outline_iterator_delete(ctx, iter) >= 0;
        }
        int state = 0;
        if (edit == PdfBookmarkEdit::Add && len(path)) {
            // MuPDF inserts before the iterator. Advance one sibling, or
            // just past the last one, to insert after the clicked row (#6837).
            state = fz_outline_iterator_next(ctx, iter);
        } else {
            // Append to the root or to the selected bookmark's children.
            if (edit == PdfBookmarkEdit::AddChild) {
                state = fz_outline_iterator_down(ctx, iter);
            }
            while (state == 0 && fz_outline_iterator_item(ctx, iter)) {
                state = fz_outline_iterator_next(ctx, iter);
            }
        }
        if (state < 0) {
            return false;
        }
        fz_outline_item item{};
        item.title = CStrTemp(title);
        item.uri = CStrTemp(PdfBookmarkUriTemp(pageNo, pos));
        return fz_outline_iterator_insert(ctx, iter, &item) >= 0;
    }
    auto* obj = PdfBookmarkAt(ctx, doc, path);
    if (!obj) {
        return false;
    }
    switch (edit) {
        case PdfBookmarkEdit::Rename:
            pdf_dict_put_drop(ctx, obj, PDF_NAME(Title), pdf_new_text_string(ctx, CStrTemp(title)));
            return true;
        case PdfBookmarkEdit::SetPage: {
            auto* dest = pdf_new_dest_from_link(ctx, doc, CStrTemp(PdfBookmarkUriTemp(pageNo, pos)), 0);
            pdf_dict_put_drop(ctx, obj, PDF_NAME(Dest), dest);
            pdf_dict_del(ctx, obj, PDF_NAME(A));
            return true;
        }
        case PdfBookmarkEdit::MoveUp:
            return SwapPdfBookmarks(ctx, pdf_dict_get(ctx, obj, PDF_NAME(Prev)), obj);
        case PdfBookmarkEdit::MoveDown:
            return SwapPdfBookmarks(ctx, obj, pdf_dict_get(ctx, obj, PDF_NAME(Next)));
        case PdfBookmarkEdit::Indent:
        case PdfBookmarkEdit::Outdent:
            return MovePdfBookmark(ctx, doc, obj, nullptr, edit);
        default:
            return false;
    }
}

// Walk the cached outline in BuildTocTree order. Without an iterator this
// counts the affected rows for the confirmation, including collapsed children.
// With an iterator it also deletes each selected subtree once. The cached
// outline stays intact until refresh, so IDs never shift during the walk.
static int WalkBookmarkDeletion(fz_context* ctx, fz_outline_iterator* iter, fz_outline* item, const Vec<u8>* selection,
                                int& id, int depth) {
    if (depth >= 64) {
        return 0;
    }
    int count = 0;
    for (; item; item = item->next) {
        id++;
        if (!selection || (id < len(*selection) && (*selection)[id])) {
            count += 1 + WalkBookmarkDeletion(ctx, nullptr, item->down, nullptr, id, depth + 1);
            // Delete advances to the next sibling, if there is one.
            if (iter && fz_outline_iterator_delete(ctx, iter) < 0) {
                fz_throw(ctx, FZ_ERROR_ARGUMENT, "cannot delete bookmark");
            }
            continue;
        }
        if (item->down) {
            if (iter && fz_outline_iterator_down(ctx, iter) != 0) {
                fz_throw(ctx, FZ_ERROR_ARGUMENT, "invalid bookmark child");
            }
            count += WalkBookmarkDeletion(ctx, iter, item->down, selection, id, depth + 1);
            if (iter && fz_outline_iterator_up(ctx, iter) != 0) {
                fz_throw(ctx, FZ_ERROR_ARGUMENT, "invalid bookmark parent");
            }
        }
        if (iter && item->next && fz_outline_iterator_next(ctx, iter) != 0) {
            fz_throw(ctx, FZ_ERROR_ARGUMENT, "invalid bookmark sibling");
        }
    }
    return count;
}

int EnginePdfBookmarkCount(EngineBase* engine, const Vec<u8>* selection) {
    if (!EngineMupdfIsPdf(engine)) {
        return 0;
    }
    auto* e = AsEngineMupdf(engine);
    ScopedRecursiveMutex scope(&e->docLock);
    int id = 0;
    return WalkBookmarkDeletion(e->Ctx(), nullptr, e->outline, selection, id, 0);
}

static bool EditPdfBookmarks(EngineBase* engine, int id, PdfBookmarkEdit edit, Str title, int pageNo, PointF pos,
                             int targetId, const Vec<u8>* selection) {
    if (!EngineMupdfIsPdf(engine)) {
        return false;
    }
    if ((edit == PdfBookmarkEdit::Add || edit == PdfBookmarkEdit::AddChild || edit == PdfBookmarkEdit::Rename) &&
        str::IsEmptyOrWhiteSpace(title)) {
        return false;
    }
    auto* e = AsEngineMupdf(engine);
    ScopedRecursiveMutex scope(&e->docLock);
    int ordinal = 0;
    Vec<int> path;
    if (!selection) {
        // Add also works without a target, e.g. from the command palette
        // or a sidebar row outside the embedded outline.
        bool found = id > 0 && FindPdfBookmarkPath(e->outline, id, ordinal, path, 0);
        if (!found && edit != PdfBookmarkEdit::Add) {
            return false;
        }
    }
    Vec<int> targetPath;
    if (edit == PdfBookmarkEdit::MoveBefore || edit == PdfBookmarkEdit::MoveAfter ||
        edit == PdfBookmarkEdit::MoveInto) {
        ordinal = 0;
        if (targetId <= 0 || !FindPdfBookmarkPath(e->outline, targetId, ordinal, targetPath, 0)) {
            return false;
        }
        // A prefix match would move a subtree into itself.
        int i = 0;
        while (i < len(path) && i < len(targetPath) && path[i] == targetPath[i]) {
            i++;
        }
        if (i == len(path)) {
            return false;
        }
    }
    if ((edit == PdfBookmarkEdit::Add || edit == PdfBookmarkEdit::AddChild || edit == PdfBookmarkEdit::SetPage) &&
        (pageNo < 1 || pageNo > e->PageCount())) {
        return false;
    }
    auto* ctx = e->Ctx();
    fz_outline_iterator* iter = nullptr;
    bool ok = false;
    bool begun = false;
    fz_var(iter);
    fz_var(ok);
    fz_var(begun);
    fz_try(ctx) {
        pdf_begin_operation(ctx, e->pdfdoc, "Edit PDF bookmarks");
        begun = true;
        if (edit == PdfBookmarkEdit::Add || edit == PdfBookmarkEdit::AddChild || edit == PdfBookmarkEdit::Delete) {
            iter = fz_new_outline_iterator(ctx, e->_doc);
        }
        if (selection) {
            int current = 0;
            ok = iter && WalkBookmarkDeletion(ctx, iter, e->outline, selection, current, 0) > 0 &&
                 current + 1 == len(*selection);
        } else if (len(targetPath)) {
            auto* obj = PdfBookmarkAt(ctx, e->pdfdoc, path);
            auto* target = PdfBookmarkAt(ctx, e->pdfdoc, targetPath);
            ok = obj && MovePdfBookmark(ctx, e->pdfdoc, obj, target, edit);
        } else {
            ok = ApplyPdfBookmarkEdit(ctx, e, iter, path, edit, title, pageNo, pos);
        }
        if (ok) {
            pdf_end_operation(ctx, e->pdfdoc);
        } else {
            pdf_abandon_operation(ctx, e->pdfdoc);
        }
        begun = false;
    }
    fz_always(ctx) {
        fz_drop_outline_iterator(ctx, iter);
    }
    fz_catch(ctx) {
        if (begun) {
            pdf_abandon_operation(ctx, e->pdfdoc);
        }
        fz_report_error(ctx);
        ok = false;
    }
    if (ok) {
        e->modifiedAnnotations = true;
        e->pdfBookmarkRevision++;
    }
    return ok;
}

bool EngineEditPdfBookmark(EngineBase* engine, int id, PdfBookmarkEdit edit, Str title, int pageNo, PointF pos,
                           int targetId) {
    return EditPdfBookmarks(engine, id, edit, title, pageNo, pos, targetId, nullptr);
}

bool EngineDeletePdfBookmarks(EngineBase* engine, const Vec<u8>& selection) {
    return EditPdfBookmarks(engine, 0, PdfBookmarkEdit::Delete, {}, 0, {}, 0, &selection);
}

int EnginePdfBookmarkRevision(EngineBase* engine) {
    auto* e = AsEngineMupdf(engine);
    return e ? e->pdfBookmarkRevision : 0;
}

void EngineRefreshPdfBookmarks(EngineBase* engine, const Func0& onChanged) {
    auto* e = AsEngineMupdf(engine);
    if (!e || !e->pdfBookmarkRevision) {
        return;
    }
    auto* ctx = e->Ctx();
    fz_outline* oldOutline = nullptr;
    TocTree* oldTree = nullptr;
    {
        ScopedRecursiveMutex scope(&e->docLock);
        fz_outline* outline = nullptr;
        fz_var(outline);
        fz_try(ctx) {
            outline = fz_load_outline(ctx, e->_doc);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            return;
        }
        AtomicIntSet(&e->headingTocCancel, 1);
        e->headingTocStarted = true;
        oldOutline = e->outline;
        oldTree = e->tocTree;
        e->outline = outline;
        e->tocTree = nullptr;
        e->pdfBookmarkRevision++;
    }
    if (onChanged.IsValid()) {
        onChanged.Call();
    }
    DestroyTocTree(oldTree);
    fz_drop_outline(ctx, oldOutline);
}

// engine-owned; do not delete
IPageDestination* EngineMupdf::GetNamedDest(Str name) {
    if (!pdfdoc) {
        return nullptr;
    }
    auto* ctx = Ctx();
    IPageDestination* pageDest = nullptr;
    ScopedRecursiveMutex scope2(&docLock);
    TempStr uri = str::JoinTemp(StrL("#nameddest="), name);
    float zoom = 0;
    RectF r;
    int pageNo = ResolveLink(ctx, _doc, uri, nullptr, nullptr, &zoom, &r);
    if (pageNo < 0) {
        return nullptr;
    }

    // kDestUseDefault dx/dy selects the /XYZ path in DisplayModel::ScrollTo
    // (IsEmpty would also work for 0,0 but would treat unspecified as bottom).
    pageDest = NewSimpleDest(arena, pageNo, r, zoom);
    return pageDest;
}

// Resolve a PDF destination (array, name, or string) to a 1-based page number.
// Returns 0 if the dest is missing or cannot be resolved safely.
static int PageNoFromPdfDest(fz_context* ctx, pdf_document* doc, pdf_obj* dest) {
    if (!dest) {
        return 0;
    }
    dest = pdf_resolve_indirect(ctx, dest);
    if (pdf_is_name(ctx, dest) || pdf_is_string(ctx, dest)) {
        dest = pdf_lookup_dest(ctx, doc, dest);
        dest = pdf_resolve_indirect(ctx, dest);
    }
    if (!pdf_is_array(ctx, dest) || pdf_array_len(ctx, dest) < 1) {
        return 0;
    }
    pdf_obj* pageObj = pdf_array_get(ctx, dest, 0);
    if (pdf_is_int(ctx, pageObj)) {
        // PDF destination integers are zero-based page indices
        int n = pdf_to_int(ctx, pageObj);
        return n >= 0 ? n + 1 : 0;
    }
    int n = pdf_lookup_page_number(ctx, doc, pageObj);
    return n >= 0 ? n + 1 : 0;
}

// Catalog /OpenAction → 1-based page, only for safe internal GoTo (issue #1631).
// Rejects URI/Launch/GoToR/JavaScript and other action types that could leave the PDF.
int EngineMupdf::GetOpenActionPageNo() {
    if (!pdfdoc) {
        return 0;
    }
    auto* ctx = Ctx();
    ScopedRecursiveMutex scope(&docLock);

    int pageNo = 0;
    fz_var(pageNo);
    fz_try(ctx) {
        pdf_obj* root = pdf_dict_gets(ctx, pdf_trailer(ctx, pdfdoc), "Root");
        pdf_obj* open = pdf_dict_gets(ctx, root, "OpenAction");
        if (!open) {
            // no open action
        } else if (pdf_is_array(ctx, open)) {
            // legacy: OpenAction is a destination array
            pageNo = PageNoFromPdfDest(ctx, pdfdoc, open);
        } else if (pdf_is_dict(ctx, open)) {
            pdf_obj* s = pdf_dict_get(ctx, open, PDF_NAME(S));
            if (pdf_name_eq(ctx, s, PDF_NAME(GoTo))) {
                pageNo = PageNoFromPdfDest(ctx, pdfdoc, pdf_dict_get(ctx, open, PDF_NAME(D)));
            } else if (pdf_name_eq(ctx, s, PDF_NAME(Named))) {
                // Only absolute page jumps at open; Next/Prev need a current page.
                pdf_obj* n = pdf_dict_get(ctx, open, PDF_NAME(N));
                if (pdf_name_eq(ctx, n, PDF_NAME(FirstPage))) {
                    pageNo = 1;
                } else if (pdf_name_eq(ctx, n, PDF_NAME(LastPage))) {
                    pageNo = pageCount > 0 ? pageCount : 0;
                }
            }
            // deliberately ignore URI, Launch, GoToR, JavaScript, etc.
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        pageNo = 0;
    }
    if (pageNo < 1 || (pageCount > 0 && pageNo > pageCount)) {
        return 0;
    }
    return pageNo;
}

// return a page but only if is fully loaded
FzPageInfo* EngineMupdf::GetFzPageInfoFast(int pageNo) {
    ScopedRecursiveMutex scope(&pagesLock);
    ReportIf(pageNo < 1 || pageNo > pageCount);
    FzPageInfo* pageInfo = PageInfoByPageNo(pageNo);
    if (!pageInfo || !pageInfo->page || !pageInfo->fullyLoaded) {
        return nullptr;
    }
    return pageInfo;
}

static IPageElement* NewFzComment(Str comment, int pageNo, RectF rect) {
    auto* res = new PageElementComment(comment);
    res->pageNo = pageNo;
    res->rect = rect;
    return res;
}

// An old SumatraPDF round-trip bug grew the line separator in annotation
// contents by one CR on every save: "\r\n" became "\r\r\n", then "\r\r\r\n" and
// so on. GDI draws each of those as its own break, so a short note renders as a
// tall column of blank lines (issue #2873). No producer writes a CR run before a
// LF, so collapse each such run to a single LF. A run of bare CRs is left alone
// (one LF each): that is PDF's own line separator, where "\r\r" really is a
// blank line. Trailing blank lines are dropped either way -- they only make the
// hover tip taller.
static Str NormalizeCommentNewlinesTemp(Str s) {
    if (!str::ContainsChar(s, '\r')) {
        Str res = str::DupTemp(s);
        str::TrimWSInPlace(res, str::TrimOpt::Right);
        return res;
    }
    str::Builder b;
    int n = len(s);
    for (int i = 0; i < n; i++) {
        char c = s.s[i];
        if (c != '\r') {
            b.AppendChar(c);
            continue;
        }
        int j = i;
        while (j < n && s.s[j] == '\r') {
            j++;
        }
        b.AppendChar('\n');
        if (j < n && s.s[j] == '\n') {
            i = j; // the whole CR run plus its LF is one break
        }
    }
    Str res = ToStrTemp(b);
    str::TrimWSInPlace(res, str::TrimOpt::Right);
    return res;
}

// Acrobat hover tooltip for a form field is /TU. pdf_annot_field_label also
// falls back to /T (the field name) and "Unnamed", which are not tooltips.
// must be called inside fz_try
static Str WidgetTooltipTemp(fz_context* ctx, pdf_annot* annot) {
    pdf_obj* tu = pdf_dict_get_inheritable(ctx, pdf_annot_obj(ctx, annot), PDF_NAME(TU));
    if (!tu) {
        return {};
    }
    const char* s = pdf_to_text_string(ctx, tu);
    if (!s || !s[0]) {
        return {};
    }
    return Str(s);
}

// must be called inside fz_try
static Str GetAnnotAuthor(fz_context* ctx, pdf_annot* annot) {
    if (!AtomicBoolGet(&gShowAnnotAuthorInTooltip) || !pdf_annot_has_author(ctx, annot)) {
        return {};
    }

    Str author = Str(pdf_annot_author(ctx, annot));
    return str::IsEmptyOrWhiteSpace(author) ? Str{} : author;
}

// FreeText already draws its contents on the page, so its tip only has the
// optional author.
// must be called inside fz_try
static IPageElement* MakePdfCommentFromPdfAnnot(fz_context* ctx, int pageNo, pdf_annot* annot) {
    fz_rect rect = pdf_bound_annot(ctx, annot);
    auto tp = pdf_annot_type(ctx, annot);
    Str contents = NormalizeCommentNewlinesTemp(Str(pdf_annot_contents(ctx, annot)));
    Str author = GetAnnotAuthor(ctx, annot);
    if (str::IsEmptyOrWhiteSpace(contents)) {
        contents = {};
    }

    if (tp == PDF_ANNOT_FREE_TEXT) {
        contents = {};
    }

    Str s = contents;
    if (len(author) > 0) {
        TempStr authorLine = fmt("Author: %s", author);
        s = contents ? str::JoinTemp(contents, StrL("\n"), authorLine) : authorLine;
    }
    if (len(s) == 0) {
        return nullptr;
    }
    return NewFzComment(s, pageNo, ToRectF(rect));
}

// must be called inside fz_try
static void RebuildCommentsFromAnnotationsInner(fz_context* ctx, pdf_annot* annot, int pageNo,
                                                Vec<IPageElement*>& comments) {
    auto tp = pdf_annot_type(ctx, annot);
    // only used to tell an empty annotation from one with something to show;
    // MakePdfCommentFromPdfAnnot() below re-reads the contents in full
    Str contents = Str(pdf_annot_contents(ctx, annot)); // don't free
    bool isContentsEmpty = len(contents) == 0;
    Str author = GetAnnotAuthor(ctx, annot);
    bool isEmpty = isContentsEmpty && len(author) == 0;

    if (PDF_ANNOT_FILE_ATTACHMENT == tp) {
        pdf_filespec_params fileParams = {};
        pdf_obj* fs = pdf_annot_filespec(ctx, annot);
        int num = pdf_to_num(ctx, pdf_annot_obj(ctx, annot));
        pdf_get_filespec_params(ctx, fs, &fileParams);
        const char* attname = fileParams.filename;
        fz_rect rect = pdf_bound_annot(ctx, annot);
        if (len(attname) == 0 || fz_is_empty_rect(rect) || !pdf_is_embedded_file(ctx, fs)) {
            return;
        }

        auto* dest = new PageDestination();
        dest->kind = kindDestinationLaunchEmbedded;
        dest->value = str::Dup(Str(attname));
        dest->embedObjNum = num;

        auto* el = new PageElementDestination(dest);
        el->pageNo = pageNo;
        el->rect = ToRectF(rect);

        VecAppend(comments, el);
        // TODO: expose /Contents in addition to the file path
        return;
    }

    // Acrobat hover tooltip for a form field is /TU. Widgets live on
    // page->widgets, not page->annots, and pdfcomment/hyperref buttons are
    // usually read-only — skipping those left no tip at all (issue #2083).
    if (tp == PDF_ANNOT_WIDGET) {
        Str tu = WidgetTooltipTemp(ctx, annot);
        if (len(tu) == 0) {
            return;
        }
        fz_rect rect = pdf_bound_annot(ctx, annot);
        if (fz_is_empty_rect(rect)) {
            return;
        }
        VecAppend(comments, NewFzComment(tu, pageNo, ToRectF(rect)));
        return;
    }

    if (tp == PDF_ANNOT_FREE_TEXT || !isEmpty) {
        auto* comment = MakePdfCommentFromPdfAnnot(ctx, pageNo, annot);
        if (comment) {
            VecAppend(comments, comment);
        }
    }
}

static void RebuildCommentsFromAnnotations(fz_context* ctx, FzPageInfo* pageInfo) {
    DeleteVecMembers(pageInfo->comments);

    Vec<IPageElement*>& comments = pageInfo->comments;

    auto* page = pageInfo->page;
    if (!page) {
        return;
    }
    auto* pdfpage = pdf_page_from_fz_page(ctx, page);
    int pageNo = pageInfo->pageNo;

    pdf_annot* annot;
    for (annot = pdf_first_annot(ctx, pdfpage); annot; annot = pdf_next_annot(ctx, annot)) {
        fz_try(ctx) {
            RebuildCommentsFromAnnotationsInner(ctx, annot, pageNo, comments);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
        }
    }
    // form widgets are a separate list from markup annotations
    for (annot = pdf_first_widget(ctx, pdfpage); annot; annot = pdf_next_widget(ctx, annot)) {
        fz_try(ctx) {
            RebuildCommentsFromAnnotationsInner(ctx, annot, pageNo, comments);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
        }
    }

    // re-order list into top-to-bottom order (i.e. last-to-first)
    VecReverse(comments);
}

enum class StextRun {
    Contents,
    WholePage
};

// WholePage includes annotations and widgets so their text can be selected and searched (issue #1649).
// list: the page's display list, replayed instead of running the page. An
// ebook page shapes its text on every run, so this saves a shaping pass; only
// for pages without annotations, since the list has those too.
static fz_stext_page* NewStextPage(fz_context* ctx, fz_page* page, const fz_stext_options* options, fz_cookie* cookie,
                                   StextRun run, fz_display_list* list = nullptr) {
    if (!page) {
        return nullptr;
    }
    fz_stext_page* text = fz_new_stext_page(ctx, fz_bound_page(ctx, page));
    fz_device* dev = nullptr;
    fz_var(dev);
    fz_try(ctx) {
        dev = fz_new_stext_device(ctx, text, options);
        if (list) {
            fz_run_display_list(ctx, list, dev, fz_identity, fz_infinite_rect, cookie);
        } else if (run == StextRun::Contents) {
            fz_run_page_contents(ctx, page, dev, fz_identity, cookie);
        } else {
            fz_run_page(ctx, page, dev, fz_identity, cookie);
        }
        fz_close_device(ctx, dev);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
    }
    fz_catch(ctx) {
        fz_drop_stext_page(ctx, text);
        fz_rethrow(ctx);
    }
    return text;
}

enum class PageLockMode {
    Wait,
    Try
};

class PageRenderScope : NonCopyable {
    EngineMupdf* engine = nullptr;

  public:
    explicit PageRenderScope(EngineMupdf* e, PageLockMode mode = PageLockMode::Wait) {
        if (mode == PageLockMode::Wait) {
            e->pagesLock.Lock();
            e->renderLock.Lock();
        } else {
            if (!e->pagesLock.TryLock()) {
                return;
            }
            if (!e->renderLock.TryLock()) {
                e->pagesLock.Unlock();
                return;
            }
        }
        engine = e;
    }

    ~PageRenderScope() {
        if (engine) {
            engine->renderLock.Unlock();
            engine->pagesLock.Unlock();
        }
    }

    EngineMupdf* GetEngine() const { return engine; }
};

static FzPageInfo* GetFzPageInfoLocked(const PageRenderScope& scope, Location loc, bool loadQuick, fz_cookie* cookie) {
    EngineMupdf* e = scope.GetEngine();
    if (!e) {
        return nullptr;
    }
    auto* ctx = e->Ctx();
    // docLock too: loading a page loads its annotations and has MuPDF generate
    // their appearance streams, reading the same pdf objects the UI thread
    // rewrites when an annotation is edited. Without this, editing one while
    // the annotation-loading or heading-TOC thread walks the pages is a
    // use-after-free (and trips mupdf's local_xref_nesting assert).
    ScopedRecursiveMutex docScope(&e->docLock);

    ReportIf(!loc.IsValid());
    if (!loc.IsValid()) {
        return nullptr;
    }

    // an unlaid chapter has only its placeholder page; lay it out now so
    // loc.page beyond 1 becomes valid
    if (!e->IsChapterLaidOut(loc.chapter)) {
        e->LayOutChapter(loc.chapter);
    }
    loc = e->ClampLocation(loc);

    FzPageInfo* pageInfo = e->PageInfoByLoc(loc);
    ReportIf(!pageInfo);
    if (!pageInfo) {
        return nullptr;
    }
    int pageNo = e->PageNoFromLocation(loc);
    pageInfo->pageNo = pageNo;

    if (!pageInfo->page) {
        fz_try(ctx) {
            pageInfo->page = fz_load_chapter_page(ctx, e->_doc, loc.chapter - 1, loc.page - 1);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
        }
    }

    fz_page* page = pageInfo->page;
    if (!page) {
        return nullptr;
    }

    if (e->pdfdoc && !pageInfo->annotsLoaded) {
        pageInfo->annotsLoaded = true;
        fz_try(ctx) {
            // null for a page that isn't a pdf_page; pdf_first_widget()
            // dereferences it without checking (pdf_first_annot() doesn't)
            pdf_page* pdfpage = pdf_page_from_fz_page(ctx, pageInfo->page);
            pdf_annot* annot = pdfpage ? pdf_first_annot(ctx, pdfpage) : nullptr;
            while (annot) {
                Annotation* a = MakeAnnotationWrapper(e, annot, pageNo);
                if (a) {
                    VecAppend(pageInfo->annotations, a);
                }
                annot = pdf_next_annot(ctx, annot);
            }
            pdf_annot* widget = pdfpage ? pdf_first_widget(ctx, pdfpage) : nullptr;
            while (widget) {
                Annotation* a = MakeAnnotationWrapper(e, widget, pageNo);
                if (a) {
                    VecAppend(pageInfo->widgets, a);
                }
                widget = pdf_next_widget(ctx, widget);
            }
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
        }
        RebuildCommentsFromAnnotations(ctx, pageInfo);
    }

    if (loadQuick || pageInfo->fullyLoaded) {
        return pageInfo;
    }

    pageInfo->fullyLoaded = true;

    fz_stext_page* stext = nullptr;
    fz_var(stext);
    fz_stext_options opts = NewTextPageOptions(kImageTextPageFlags);
    // a pdf page's list includes its annotations, which Contents leaves out;
    // with none on the page the two runs are the same
    bool listIsContents = !e->pdfdoc || (len(pageInfo->annotations) == 0 && len(pageInfo->widgets) == 0);
    fz_display_list* list = listIsContents ? pageInfo->displayList : nullptr;
    fz_try(ctx) {
        stext = NewStextPage(ctx, page, &opts, cookie, StextRun::Contents, list);
        // a list built before the chapter's layout finished is empty, while the
        // page would already run with content: don't cache that as the text
        if (list && stext && !stext->first_block) {
            fz_drop_stext_page(ctx, stext);
            stext = NewStextPage(ctx, page, &opts, cookie, StextRun::Contents, nullptr);
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    fz_link* link = nullptr;
    fz_try(ctx) {
        link = fz_load_links(ctx, page);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        link = nullptr;
    }
    link = FixupPageLinks(link);
    if (e->pdfdoc) {
        fz_link* btnLinks = nullptr;
        fz_try(ctx) {
            pdf_page* pdfpage = pdf_page_from_fz_page(ctx, page);
            btnLinks = MakePushButtonWidgetLinks(ctx, e->pdfdoc, pdfpage, pageNo);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            btnLinks = nullptr;
        }
        // appended, not prepended: a real /Link annotation covering the same
        // spot is still preferred (see FixupPageLinks)
        fz_link** tail = &link;
        while (*tail) {
            tail = &(*tail)->next;
        }
        *tail = btnLinks;
    }
    pageInfo->retainedLinks = link;
    pdf_page* pdfpage = nullptr;
    if (e->pdfdoc) {
        fz_try(ctx) {
            pdfpage = pdf_page_from_fz_page(ctx, page);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            pdfpage = nullptr;
        }
    }
    while (link) {
        auto* pel = NewLinkDestination(pageNo, e, link, nullptr);
        if (pel) {
            pel->loc = pageInfo->loc;
            // a link that goes somewhere in this document has no URL to show,
            // so show the description the PDF gives it, like other viewers do
            auto* dest = (PageDestinationMupdf*)pel->AsLink();
            if (dest && (link->flags & FZ_LINK_FLAG_NOTEREF)) {
                dest->isNoteRef = true;
            }
            if (dest && dest->pageNo == 1 && pageNo != 1 && dest->GetDestPoint().y <= 0.f &&
                !IsExternalLink(FzGetURL(link, nullptr))) {
                dest->isBrokenPdfFootnote = IsPdfFootnoteLink(ctx, e->pdfdoc, pdfpage, pageNo, link->rect);
            }
            if (dest && len(dest->GetValue()) == 0) {
                dest->value = PdfLinkContents(ctx, e->pdfdoc, pdfpage, pageNo, link->rect);
            }
            PdfLinkQuads(ctx, e->pdfdoc, pdfpage, pageNo, link->rect, pel->quads);
            VecAppend(pageInfo->links, pel);
        }
        link = link->next;
    }

    if (e->pdfdoc && pdfpage) {
        fz_try(ctx) {
            AppendJsMenuLinks(ctx, e->pdfdoc, pdfpage, pageNo, pageInfo->links);
            ApplyEplanHighlights(ctx, e->pdfdoc, pdfpage, pageNo, pageInfo->links, &e->eplanHighlightChecked);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
        }
    }

    if (!stext) {
        return pageInfo;
    }

    if (!e->disableAutoLinks) {
        FzLinkifyPageText(pageInfo, stext);
    }
    FzFindImagePositions(ctx, pageNo, pageInfo->loc, pageInfo->images, stext);
    fz_drop_stext_page(ctx, stext);
    return pageInfo;
}

// like GetFzPageInfo() but fails if we can't acquire locks
// prevents blocking main thread due to render thread keeping the lock
// https://github.com/sumatrapdfreader/sumatrapdf/issues/4145
// https://github.com/sumatrapdfreader/sumatrapdf/issues/4187
FzPageInfo* EngineMupdf::GetFzPageInfoCanFail(int pageNo) {
    PageRenderScope scope(this, PageLockMode::Try);
    // GetFzPageInfoLocked() needs docLock; take it here too so this stays the
    // "give up rather than block the UI thread" path it exists to be
    if (!scope.GetEngine() || !docLock.TryLock()) {
        return nullptr;
    }
    defer {
        docLock.Unlock();
    };
    return GetFzPageInfoLocked(scope, LocationFromPageNo(pageNo), true, nullptr);
}

// Maybe: handle FZ_ERROR_TRYLATER, which can happen when parsing from network.
// (I don't think we read from network now).
// Maybe: when loading fully, cache extracted text in FzPageInfo
// so that we don't have to re-do fz_new_stext_page_from_page() when doing search
FzPageInfo* EngineMupdf::GetFzPageInfo(int pageNo, bool loadQuick, fz_cookie* cookie) {
    Location loc = LocationFromPageNo(pageNo);
    // a chapter not laid out yet counts as one placeholder page, so a page
    // number past that is unknown until the chapters before it are laid out
    // (a fresh engine in BenchLoadPage / TestPageLinks); past the end it stays
    // invalid and is not a page
    for (int c = 1; !loc.IsValid() && pageNo >= 1 && c <= ChapterCount(); c++) {
        if (IsChapterLaidOut(c)) {
            continue;
        }
        ChapterPageCount(c);
        loc = LocationFromPageNo(pageNo);
    }
    if (!loc.IsValid()) {
        return nullptr;
    }
    return GetFzPageInfo(loc, loadQuick, cookie);
}

FzPageInfo* EngineMupdf::GetFzPageInfo(Location loc, bool loadQuick, fz_cookie* cookie) {
    PageRenderScope scope(this);
    return GetFzPageInfoLocked(scope, loc, loadQuick, cookie);
}

// hot path (Transform/CvtToScreen/GetTileRes for every PDF page render), so
// avoid pagesLock when the answer doesn't need it: a reflow doc shares one
// mediabox across every page, and a single-chapter (non-reflow) doc's page
// vector is fully built at load and never grows afterward.
RectF EngineMupdf::PageMediabox(int pageNo) {
    // a reflow doc has one mediabox for every page, so answer even for a page
    // number a caller hasn't resynced yet: a restyle (ApplyReflowThemeCss)
    // resets the chapter table, shrinking pageCount under DisplayModel.
    // reflowPagesVary: fixed-layout chapters measured to different sizes.
    if (isReflowable && !reflowPagesVary) {
        return reflowMediabox;
    }
    if (isReflowable) {
        if (pageNo < 1 || pageNo > pageCount) {
            return reflowMediabox;
        }
        ScopedRecursiveMutex scope(&pagesLock);
        FzPageInfo* pi = PageInfoByPageNo(pageNo);
        return pi && !pi->mediabox.IsEmpty() ? pi->mediabox : reflowMediabox;
    }
    ReportIf(pageNo < 1 || pageNo > pageCount);
    if (pageNo < 1 || pageNo > pageCount) {
        return {};
    }
    if (HasChapters()) {
        // chaptered non-reflow docs don't exist today; stay safe if one ever does
        FzPageInfo* pi = PageInfoByPageNo(pageNo);
        return pi ? pi->mediabox : RectF{};
    }
    if (len(chapterPages) < 1 || !chapterPages[0]) {
        return {};
    }
    Vec<FzPageInfo*>* v = chapterPages[0];
    if (pageNo > len(*v)) {
        return {};
    }
    return (*v)[pageNo - 1]->mediabox;
}

// Boxes the page (or an ancestor /Pages node) actually names. Crop/Bleed/Trim/Art
// default to Crop/Media when absent; we skip those so the overlay only draws
// what is in the file (issue #814). Rects are in the same space as PageMediabox.
void EngineMupdf::GetPdfPageBoxes(int pageNo, Vec<PdfPageBox>& out) {
    VecReset(out);
    if (!pdfdoc || pageNo < 1 || pageNo > pageCount) {
        return;
    }
    FzPageInfo* pi = GetFzPageInfo(pageNo, true);
    if (!pi || !pi->page) {
        return;
    }
    fz_context* ctx = Ctx();
    ScopedRecursiveMutex scope(&docLock);
    pdf_page* page = nullptr;
    fz_try(ctx) {
        page = pdf_page_from_fz_page(ctx, pi->page);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return;
    }
    if (!page) {
        return;
    }

    struct BoxSpec {
        pdf_obj* name;
        PdfPageBoxKind kind;
        fz_box_type fzBox;
    };
    const BoxSpec specs[] = {
        {PDF_NAME(MediaBox), PdfPageBoxKind::Media, FZ_MEDIA_BOX},
        {PDF_NAME(CropBox), PdfPageBoxKind::Crop, FZ_CROP_BOX},
        {PDF_NAME(BleedBox), PdfPageBoxKind::Bleed, FZ_BLEED_BOX},
        {PDF_NAME(TrimBox), PdfPageBoxKind::Trim, FZ_TRIM_BOX},
        {PDF_NAME(ArtBox), PdfPageBoxKind::Art, FZ_ART_BOX},
    };
    for (const BoxSpec& spec : specs) {
        pdf_obj* obj = nullptr;
        fz_rect r{};
        fz_try(ctx) {
            obj = pdf_dict_get_inheritable(ctx, page->obj, spec.name);
            if (pdf_is_array(ctx, obj)) {
                r = pdf_bound_page(ctx, page, spec.fzBox);
            }
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            obj = nullptr;
        }
        if (!pdf_is_array(ctx, obj)) {
            continue;
        }
        PdfPageBox box;
        box.kind = spec.kind;
        box.rect = ToRectF(r);
        if (box.rect.IsEmpty()) {
            continue;
        }
        VecAppend(out, box);
    }
}

// returns a kept reference to the cached "View" display list for the page,
// building+caching it on first call. Caller must fz_drop_display_list when done.
// must be called with pi->renderLock held (this both protects pi->displayList
// and serializes the page-running done by fz_new_display_list_from_page).
static fz_display_list* GetOrBuildPageDisplayList(FzPageInfo* pi, fz_context* ctx) {
    if (!pi->displayList) {
        fz_display_list* list = nullptr;
        fz_try(ctx) {
            list = fz_new_display_list_from_page(ctx, pi->page);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            list = nullptr;
        }
        pi->displayList = list;
    }
    if (!pi->displayList) {
        return nullptr;
    }
    return fz_keep_display_list(ctx, pi->displayList);
}

// Like fz_new_bbox_device(), but bounds what is actually *visible on the page*,
// which is what "Fit Content" needs. Two differences from the mupdf device:
//
//  - every op's bounds are clipped to the page rect before being unioned, so
//    ink drawn outside the page contributes nothing. Print-ready PDFs draw crop
//    and registration marks in the bleed area, outside the media box.
//  - paths are bounded per subpath rather than as one rect. All four corners'
//    crop marks are typically emitted as a single path, so its overall bounds
//    span (and overhang) the whole page; clipping *that* to the page reports a
//    full-page content box and makes Fit Content a no-op (that is what page 2 of
//    a print-ready book PDF looked like: content 500.6x643.6 of a 501.1x643.7
//    page, all of it from two crop-mark paths).
//
// Clip paths are still bounded as a whole: a clip is a region, not ink, and its
// bbox is the conservative thing to intersect subsequent ops against.
constexpr int kContentBboxStackSize = 96;

typedef struct {
    fz_device super;
    fz_rect* result;
    fz_rect pageRect;
    int top;
    fz_rect stack[kContentBboxStackSize];
    // mask content and tiles are ignored
    int ignore;
} fz_content_bbox_device;

static void fz_content_bbox_add_rect(fz_device* dev, fz_rect rect, bool clip) {
    fz_content_bbox_device* d = (fz_content_bbox_device*)dev;

    if (0 < d->top && d->top <= kContentBboxStackSize) {
        rect = fz_intersect_rect(rect, d->stack[d->top - 1]);
    }
    if (!clip && d->top <= kContentBboxStackSize && !d->ignore) {
        // only the part that lands on the page is content. Disjoint rects
        // intersect to an invalid one, which fz_union_rect() ignores - so ink
        // fully outside the page contributes nothing
        *d->result = fz_union_rect(*d->result, fz_intersect_rect(rect, d->pageRect));
    }
    if (clip && ++d->top <= kContentBboxStackSize) {
        d->stack[d->top - 1] = rect;
    }
}

// walks a path and hands each subpath's bounds to the device separately
struct ContentBBoxPathWalk {
    fz_context* ctx;
    fz_device* dev;
    fz_matrix ctm;
    const fz_stroke_state* stroke;
    fz_rect cur;
    bool haveCur;
    // a subpath that is only a moveto draws nothing; fz_bound_path() skips
    // those too ("trailing moves are ignored")
    bool haveSegment;
};

static void fz_content_bbox_walk_flush(ContentBBoxPathWalk* w) {
    bool draws = w->haveCur && w->haveSegment;
    w->haveCur = false;
    w->haveSegment = false;
    if (!draws) {
        return;
    }
    fz_rect r = fz_transform_rect(w->cur, w->ctm);
    if (w->stroke) {
        r = fz_adjust_rect_for_stroke(w->ctx, r, w->stroke, w->ctm);
    }
    fz_content_bbox_add_rect(w->dev, r, false);
}

static void fz_content_bbox_walk_point(ContentBBoxPathWalk* w, float x, float y) {
    if (!w->haveCur) {
        w->cur = fz_make_rect(x, y, x, y);
        w->haveCur = true;
        return;
    }
    w->cur.x0 = std::min(w->cur.x0, x);
    w->cur.y0 = std::min(w->cur.y0, y);
    w->cur.x1 = std::max(w->cur.x1, x);
    w->cur.y1 = std::max(w->cur.y1, y);
}

static void fz_content_bbox_walk_moveto(fz_context*, void* arg, float x, float y) {
    auto* w = (ContentBBoxPathWalk*)arg;
    // a moveto starts a new subpath, so the previous one is complete
    fz_content_bbox_walk_flush(w);
    fz_content_bbox_walk_point(w, x, y);
}

static void fz_content_bbox_walk_lineto(fz_context*, void* arg, float x, float y) {
    auto* w = (ContentBBoxPathWalk*)arg;
    w->haveSegment = true;
    fz_content_bbox_walk_point(w, x, y);
}

// bounding the control points is what fz_bound_path() does too: conservative,
// but it never reports less than the curve covers
static void fz_content_bbox_walk_curveto(fz_context*, void* arg, float x1, float y1, float x2, float y2, float x3,
                                         float y3) {
    auto* w = (ContentBBoxPathWalk*)arg;
    w->haveSegment = true;
    fz_content_bbox_walk_point(w, x1, y1);
    fz_content_bbox_walk_point(w, x2, y2);
    fz_content_bbox_walk_point(w, x3, y3);
}

static void fz_content_bbox_walk_closepath(fz_context*, void*) {
    // the subpath is closed but not yet finished: it stays current until the
    // next moveto (or the end of the path)
}

static void fz_content_bbox_add_path(fz_context* ctx, fz_device* dev, const fz_path* path,
                                     const fz_stroke_state* stroke, fz_matrix ctm) {
    static const fz_path_walker walker = {
        fz_content_bbox_walk_moveto,
        fz_content_bbox_walk_lineto,
        fz_content_bbox_walk_curveto,
        fz_content_bbox_walk_closepath,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
    };
    ContentBBoxPathWalk w{ctx, dev, ctm, stroke, fz_empty_rect, false, false};
    fz_walk_path(ctx, path, &walker, &w);
    fz_content_bbox_walk_flush(&w);
}

// Paint that leaves the paper as it was: fully transparent, or white. Many
// generators fill the whole page white before drawing anything, which made
// the content box the whole page and Fit Content a no-op. White ink on
// something colored still counts through that something. From the
// SumatraPDF+ fork (tinypocket).
static bool fz_content_bbox_is_blank(fz_context* ctx, fz_colorspace* cs, const float* color, float alpha,
                                     fz_color_params cp) {
    if (alpha <= 0.0f) {
        return true;
    }
    if (!cs || !color) {
        return false;
    }
    float rgb[3] = {0, 0, 0};
    bool ok = true;
    fz_try(ctx) {
        fz_convert_color(ctx, cs, color, fz_device_rgb(ctx), rgb, nullptr, cp);
    }
    fz_catch(ctx) {
        ok = false;
    }
    return ok && rgb[0] >= 0.99f && rgb[1] >= 0.99f && rgb[2] >= 0.99f;
}

static void fz_content_bbox_fill_path(fz_context* ctx, fz_device* dev, const fz_path* path, int /*evenOdd*/,
                                      fz_matrix ctm, fz_colorspace* cs, const float* color, float alpha,
                                      fz_color_params cp) {
    if (fz_content_bbox_is_blank(ctx, cs, color, alpha, cp)) {
        return;
    }
    fz_content_bbox_add_path(ctx, dev, path, nullptr, ctm);
}

static void fz_content_bbox_stroke_path(fz_context* ctx, fz_device* dev, const fz_path* path,
                                        const fz_stroke_state* stroke, fz_matrix ctm, fz_colorspace* cs,
                                        const float* color, float alpha, fz_color_params cp) {
    if (fz_content_bbox_is_blank(ctx, cs, color, alpha, cp)) {
        return;
    }
    fz_content_bbox_add_path(ctx, dev, path, stroke, ctm);
}

static void fz_content_bbox_fill_text(fz_context* ctx, fz_device* dev, const fz_text* text, fz_matrix ctm,
                                      fz_colorspace* cs, const float* color, float alpha, fz_color_params cp) {
    if (fz_content_bbox_is_blank(ctx, cs, color, alpha, cp)) {
        return;
    }
    fz_content_bbox_add_rect(dev, fz_bound_text(ctx, text, nullptr, ctm), false);
}

static void fz_content_bbox_stroke_text(fz_context* ctx, fz_device* dev, const fz_text* text,
                                        const fz_stroke_state* stroke, fz_matrix ctm, fz_colorspace* cs,
                                        const float* color, float alpha, fz_color_params cp) {
    if (fz_content_bbox_is_blank(ctx, cs, color, alpha, cp)) {
        return;
    }
    fz_content_bbox_add_rect(dev, fz_bound_text(ctx, text, stroke, ctm), false);
}

static void fz_content_bbox_fill_shade(fz_context* ctx, fz_device* dev, fz_shade* shade, fz_matrix ctm, float alpha,
                                       fz_color_params) {
    if (alpha <= 0.0f) {
        return;
    }
    fz_content_bbox_add_rect(dev, fz_bound_shade(ctx, shade, ctm), false);
}

static void fz_content_bbox_fill_image(fz_context*, fz_device* dev, fz_image*, fz_matrix ctm, float alpha,
                                       fz_color_params) {
    if (alpha <= 0.0f) {
        return;
    }
    fz_content_bbox_add_rect(dev, fz_transform_rect(fz_unit_rect, ctm), false);
}

static void fz_content_bbox_fill_image_mask(fz_context* ctx, fz_device* dev, fz_image*, fz_matrix ctm,
                                            fz_colorspace* cs, const float* color, float alpha, fz_color_params cp) {
    if (fz_content_bbox_is_blank(ctx, cs, color, alpha, cp)) {
        return;
    }
    fz_content_bbox_add_rect(dev, fz_transform_rect(fz_unit_rect, ctm), false);
}

static void fz_content_bbox_clip_path(fz_context* ctx, fz_device* dev, const fz_path* path, int /*evenOdd*/,
                                      fz_matrix ctm, fz_rect /*scissor*/) {
    fz_content_bbox_add_rect(dev, fz_bound_path(ctx, path, nullptr, ctm), true);
}

static void fz_content_bbox_clip_stroke_path(fz_context* ctx, fz_device* dev, const fz_path* path,
                                             const fz_stroke_state* stroke, fz_matrix ctm, fz_rect /*scissor*/) {
    fz_content_bbox_add_rect(dev, fz_bound_path(ctx, path, stroke, ctm), true);
}

static void fz_content_bbox_clip_text(fz_context* ctx, fz_device* dev, const fz_text* text, fz_matrix ctm,
                                      fz_rect /*scissor*/) {
    fz_content_bbox_add_rect(dev, fz_bound_text(ctx, text, nullptr, ctm), true);
}

static void fz_content_bbox_clip_stroke_text(fz_context* ctx, fz_device* dev, const fz_text* text,
                                             const fz_stroke_state* stroke, fz_matrix ctm, fz_rect /*scissor*/) {
    fz_content_bbox_add_rect(dev, fz_bound_text(ctx, text, stroke, ctm), true);
}

static void fz_content_bbox_clip_image_mask(fz_context*, fz_device* dev, fz_image*, fz_matrix ctm,
                                            fz_rect /*scissor*/) {
    fz_content_bbox_add_rect(dev, fz_transform_rect(fz_unit_rect, ctm), true);
}

static void fz_content_bbox_pop_clip(fz_context*, fz_device* dev) {
    fz_content_bbox_device* d = (fz_content_bbox_device*)dev;
    if (d->top > 0) {
        d->top--;
    }
}

static void fz_content_bbox_begin_mask(fz_context*, fz_device* dev, fz_rect rect, int /*luminosity*/, fz_colorspace*,
                                       const float*, fz_color_params) {
    fz_content_bbox_device* d = (fz_content_bbox_device*)dev;
    fz_content_bbox_add_rect(dev, rect, true);
    d->ignore++;
}

static void fz_content_bbox_end_ignore(fz_device* dev) {
    fz_content_bbox_device* d = (fz_content_bbox_device*)dev;
    if (d->ignore > 0) {
        d->ignore--;
    }
}

static void fz_content_bbox_end_mask(fz_context*, fz_device* dev, fz_function*) {
    fz_content_bbox_end_ignore(dev);
}

static void fz_content_bbox_begin_group(fz_context*, fz_device* dev, fz_rect rect, fz_colorspace*, int /*isolated*/,
                                        int /*knockout*/, int /*blendmode*/, float /*alpha*/) {
    fz_content_bbox_add_rect(dev, rect, true);
}

static void fz_content_bbox_end_group(fz_context* ctx, fz_device* dev) {
    fz_content_bbox_pop_clip(ctx, dev);
}

static int fz_content_bbox_begin_tile(fz_context*, fz_device* dev, fz_rect area, fz_rect /*view*/, float /*xstep*/,
                                      float /*ystep*/, fz_matrix ctm, int /*id*/, int /*docId*/) {
    fz_content_bbox_device* d = (fz_content_bbox_device*)dev;
    fz_content_bbox_add_rect(dev, fz_transform_rect(area, ctm), false);
    d->ignore++;
    return 0;
}

static void fz_content_bbox_end_tile(fz_context*, fz_device* dev) {
    fz_content_bbox_end_ignore(dev);
}

static fz_device* FzNewContentBBoxDevice(fz_context* ctx, fz_rect* result, fz_rect pageRect) {
    fz_content_bbox_device* d = fz_new_derived_device(ctx, fz_content_bbox_device);

    d->super.fill_path = fz_content_bbox_fill_path;
    d->super.stroke_path = fz_content_bbox_stroke_path;
    d->super.clip_path = fz_content_bbox_clip_path;
    d->super.clip_stroke_path = fz_content_bbox_clip_stroke_path;

    d->super.fill_text = fz_content_bbox_fill_text;
    d->super.stroke_text = fz_content_bbox_stroke_text;
    d->super.clip_text = fz_content_bbox_clip_text;
    d->super.clip_stroke_text = fz_content_bbox_clip_stroke_text;

    d->super.fill_shade = fz_content_bbox_fill_shade;
    d->super.fill_image = fz_content_bbox_fill_image;
    d->super.fill_image_mask = fz_content_bbox_fill_image_mask;
    d->super.clip_image_mask = fz_content_bbox_clip_image_mask;

    d->super.pop_clip = fz_content_bbox_pop_clip;

    d->super.begin_mask = fz_content_bbox_begin_mask;
    d->super.end_mask = fz_content_bbox_end_mask;
    d->super.begin_group = fz_content_bbox_begin_group;
    d->super.end_group = fz_content_bbox_end_group;

    d->super.begin_tile = fz_content_bbox_begin_tile;
    d->super.end_tile = fz_content_bbox_end_tile;

    d->result = result;
    d->pageRect = pageRect;
    d->top = 0;
    d->ignore = 0;

    *result = fz_empty_rect;

    return &d->super;
}

// The bounding box of what the page draws, optionally of only what falls in
// `region`: the display list runs with the region as its scissor, so objects
// wholly outside it (a running header, a footer line) are skipped, and the
// result is clipped to the region (a full-page background would otherwise
// cover all of it).
static RectF PageContentBoxIn(EngineMupdf* e, int pageNo, const RectF* region) {
    auto* ctx = e->Ctx();

    FzPageInfo* pageInfo = e->GetFzPageInfo(pageNo, false);
    if (!pageInfo) {
        // maybe should return a dummy size. not sure how this
        // will play with layout. The page should fail to render
        // since the doc is broken and page is missing
        return {};
    }

    RectF mediabox = pageInfo->mediabox;
    RectF limit = region ? region->Intersect(mediabox) : mediabox;
    if (limit.IsEmpty()) {
        return RectF();
    }

    fz_rect pagerect;
    fz_display_list* keptList = nullptr;
    {
        // Hold per-page lock briefly: page bounds + (re-)acquire cached display list.
        // docLock as well - see the comment in RenderPage: building the list runs
        // the page's annotations, which a concurrent annotation edit can free.
        ScopedMutex scope(&e->renderLock);
        ScopedRecursiveMutex docScope(&e->docLock);
        pagerect = fz_bound_page(ctx, pageInfo->page);
        keptList = GetOrBuildPageDisplayList(pageInfo, ctx);
    }
    if (!keptList) {
        return limit;
    }
    fz_rect scissor = pagerect;
    if (region) {
        scissor = fz_intersect_rect(pagerect, ToFzRect(limit));
    }

    // Lock-free: bbox-device run on a display list is concurrency-safe.
    fz_cookie fzcookie{};
    fz_rect rect = fz_empty_rect;
    fz_device* dev = nullptr;
    fz_var(dev);
    fz_try(ctx) {
        dev = FzNewContentBBoxDevice(ctx, &rect, pagerect);
        fz_run_display_list(ctx, keptList, dev, fz_identity, scissor, &fzcookie);
        fz_close_device(ctx, dev);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_display_list(ctx, keptList);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return limit;
    }

    if (fz_is_infinite_rect(rect)) {
        return limit;
    }

    // (an empty rect - a blank page, or nothing in the region - stays empty)
    RectF rect2 = ToRectF(rect);
    return rect2.Intersect(limit);
}

RectF EngineMupdf::PageContentBox(int pageNo, RenderTarget /*target*/) {
    return PageContentBoxIn(this, pageNo, nullptr);
}

RectF EngineMupdf::PageContentBoxWithin(int pageNo, RectF region) {
    return PageContentBoxIn(this, pageNo, &region);
}

//--- the points of the page's vector paths, for snapping a measurement to them

// a CAD page can have millions; beyond this many, the rest are ignored
constexpr int kMaxPathPoints = 500000;

struct PathPointsDevice {
    fz_device super;
    Vec<PointF>* out;
};

struct PathPointsWalk {
    Vec<PointF>* out;
    fz_matrix ctm;
};

static void PathPointsAdd(PathPointsWalk* w, float x, float y) {
    if (len(*w->out) >= kMaxPathPoints) {
        return;
    }
    fz_point p = fz_transform_point(fz_make_point(x, y), w->ctm);
    VecAppend(*w->out, PointF(p.x, p.y));
}

static void PathPointsMoveTo(fz_context*, void* arg, float x, float y) {
    PathPointsAdd((PathPointsWalk*)arg, x, y);
}

static void PathPointsLineTo(fz_context*, void* arg, float x, float y) {
    PathPointsAdd((PathPointsWalk*)arg, x, y);
}

// a curve's end point; its control points are not on the curve
static void PathPointsCurveTo(fz_context*, void* arg, float, float, float, float, float x3, float y3) {
    PathPointsAdd((PathPointsWalk*)arg, x3, y3);
}

static void PathPointsClose(fz_context*, void*) {}

static void PathPointsAddPath(fz_context* ctx, fz_device* dev, const fz_path* path, fz_matrix ctm) {
    // rectto, quadto, curvetov and curvetoy are null: fz_walk_path() then
    // reports them as movetos, linetos and curvetos
    static const fz_path_walker walker = {
        PathPointsMoveTo, PathPointsLineTo, PathPointsCurveTo, PathPointsClose, nullptr, nullptr, nullptr, nullptr,
    };
    PathPointsWalk w{((PathPointsDevice*)dev)->out, ctm};
    fz_walk_path(ctx, path, &walker, &w);
}

static void PathPointsFillPath(fz_context* ctx, fz_device* dev, const fz_path* path, int, fz_matrix ctm, fz_colorspace*,
                               const float*, float, fz_color_params) {
    PathPointsAddPath(ctx, dev, path, ctm);
}

static void PathPointsStrokePath(fz_context* ctx, fz_device* dev, const fz_path* path, const fz_stroke_state*,
                                 fz_matrix ctm, fz_colorspace*, const float*, float, fz_color_params) {
    PathPointsAddPath(ctx, dev, path, ctm);
}

// The end and corner points of the lines and curves drawn on a page, in page
// coordinates (as PageMediabox). Empty for a scan, which has no paths.
bool EngineMupdfPagePathPoints(EngineBase* engine, int pageNo, Vec<PointF>& out) {
    VecReset(out);
    EngineMupdf* epdf = AsEngineMupdf(engine);
    if (!epdf) {
        return false;
    }
    auto* ctx = epdf->Ctx();
    FzPageInfo* pageInfo = epdf->GetFzPageInfo(pageNo, false);
    if (!pageInfo) {
        return false;
    }
    fz_rect pagerect;
    fz_display_list* list = nullptr;
    {
        // as in PageContentBox()
        ScopedMutex scope(&epdf->renderLock);
        ScopedRecursiveMutex docScope(&epdf->docLock);
        pagerect = fz_bound_page(ctx, pageInfo->page);
        list = GetOrBuildPageDisplayList(pageInfo, ctx);
    }
    if (!list) {
        return false;
    }
    fz_device* dev = nullptr;
    bool ok = true;
    fz_var(dev);
    fz_try(ctx) {
        auto* d = fz_new_derived_device(ctx, PathPointsDevice);
        d->super.fill_path = PathPointsFillPath;
        d->super.stroke_path = PathPointsStrokePath;
        d->out = &out;
        dev = &d->super;
        fz_run_display_list(ctx, list, dev, fz_identity, pagerect, nullptr);
        fz_close_device(ctx, dev);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_display_list(ctx, list);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        ok = false;
    }
    return ok;
}

RectF EngineMupdf::Transform(const RectF& rect, int pageNo, float zoom, int rotation, bool inverse) {
    if (zoom <= 0) {
        Str name = FilePath();
        logf("doc: %s, pageNo: %d, zoom: %.2f\n", name, pageNo, zoom);
    }
    ReportIf(zoom <= 0);
    if (zoom <= 0) {
        zoom = 1;
    }
    fz_matrix ctm = viewctm(pageNo, zoom, rotation);
    if (inverse) {
        ctm = fz_invert_matrix(ctm);
    }
    fz_rect rect2 = ToFzRect(rect);
    rect2 = fz_transform_rect(rect2, ctm);
    return ToRectF(rect2);
}

static u32 DarkLegacySkipHash(FzPageInfo* pageInfo, float zoom, int rotation) {
    u32 h = PdfDarkModeComputeOptionsHash();
    h = (h * 31) + (u32)(zoom * 1000.f);
    h = (h * 31) + (u32)rotation;
    h = (h * 31) + (u32)kPreservePdfImagesMinSize;
    h = (h * 31) + (u32)GetPreservePdfImagesInDarkMode();
    h = (h * 31) + (u32)(pageInfo ? len(pageInfo->images) : 0);
    return h;
}

static int DarkLegacyTileFindRoot(Vec<int>& parent, int i) {
    while (parent[i] != i) {
        parent[i] = parent[parent[i]];
        i = parent[i];
    }
    return i;
}

// Some PDFs slice a single illustration into a grid of image tiles. Judged one
// at a time each tile is just a small picture: the page-dominance rule never
// fires, the decorative-strip rule throws away the thin edge pieces, and
// PdfDarkModeKeepLargestRect keeps only one tile of the set. Group tiles
// that touch into one region and let the rest of the code treat that region as
// the image.
//
// A group only counts as a tiling if its tiles actually fill its bounding box.
// Without that check, scattered figures on a busy page would chain together
// into one huge region covering unrelated page content.
//
// Fills groupOf (one entry per rect, indexing groupRect) and groupRect. Rects
// that don't group land in a group of their own, so callers see no difference
// from the ungrouped case.
static void DarkLegacyGroupImageTiles(const Vec<RectF>& rects, float tol, Vec<int>& groupOf, Vec<RectF>& groupRect) {
    VecClear(groupOf);
    VecClear(groupRect);
    int n = len(rects);
    Vec<int> parent;
    for (int i = 0; i < n; i++) {
        VecAppend(parent, i);
    }
    for (int i = 0; i < n; i++) {
        if (rects[i].IsEmpty()) {
            continue;
        }
        RectF grown = rects[i];
        grown.Inflate(tol, tol);
        for (int j = i + 1; j < n; j++) {
            if (rects[j].IsEmpty() || grown.Intersect(rects[j]).IsEmpty()) {
                continue;
            }
            int ri = DarkLegacyTileFindRoot(parent, i);
            int rj = DarkLegacyTileFindRoot(parent, j);
            if (ri != rj) {
                parent[ri] = rj;
            }
        }
    }

    Vec<RectF> bbox;
    Vec<float> tileArea;
    Vec<int> nTiles;
    for (int i = 0; i < n; i++) {
        VecAppend(bbox, RectF());
        VecAppend(tileArea, 0.f);
        VecAppend(nTiles, 0);
    }
    for (int i = 0; i < n; i++) {
        if (rects[i].IsEmpty()) {
            continue;
        }
        int r = DarkLegacyTileFindRoot(parent, i);
        bbox[r] = nTiles[r] == 0 ? rects[i] : bbox[r].Union(rects[i]);
        tileArea[r] += rects[i].dx * rects[i].dy;
        nTiles[r]++;
    }
    for (int i = 0; i < n; i++) {
        if (nTiles[i] < 2) {
            continue;
        }
        float bboxArea = bbox[i].dx * bbox[i].dy;
        if (bboxArea <= 0.f || tileArea[i] < bboxArea * 0.85f) {
            nTiles[i] = 0; // scattered images, not a tiling - dissolve the group
        }
    }

    Vec<int> rootToGroup;
    for (int i = 0; i < n; i++) {
        VecAppend(rootToGroup, -1);
    }
    for (int i = 0; i < n; i++) {
        int r = DarkLegacyTileFindRoot(parent, i);
        if (rects[i].IsEmpty() || nTiles[r] < 2) {
            VecAppend(groupOf, len(groupRect));
            VecAppend(groupRect, rects[i]);
            continue;
        }
        if (rootToGroup[r] < 0) {
            rootToGroup[r] = len(groupRect);
            VecAppend(groupRect, bbox[r]);
        }
        VecAppend(groupOf, rootToGroup[r]);
    }
}

// find the images on the page whose colors the dark-mode bitmap recolor
// should preserve (photos, artwork) and cache their absolute device rects
static void BuildPageDarkLegacySkipRects(EngineMupdf* engine, FzPageInfo* pageInfo, float zoom, int rotation,
                                         u32 hash) {
    VecClear(pageInfo->darkLegacySkipDevAbs);
    pageInfo->darkLegacyArtworkPageBottom = 0.f;
    pageInfo->darkLegacySkipHash = hash;
    pageInfo->darkLegacySkipZoom = zoom;
    pageInfo->darkLegacySkipRotation = rotation;

    if (!pageInfo->page || len(pageInfo->images) == 0) {
        return;
    }
    fz_context* ctx = engine->Ctx();
    fz_page* page = pageInfo->page;
    fz_matrix ctm = engine->viewctm(page, zoom, rotation);
    int minDx = kPreservePdfImagesMinSize;
    int minDy = minDx;

    RectF pageBounds = pageInfo->mediabox;
    if (pageBounds.IsEmpty()) {
        pageBounds = ToRectF(fz_bound_page(ctx, page));
    }
    float pageArea = pageBounds.dx * pageBounds.dy;
    if (pageArea <= 0.f) {
        pageArea = 1.f;
    }

    int nImages = len(pageInfo->images);
    Vec<RectF> imgPageRects;
    Vec<RectF> imgOnPageRects;
    for (int imgIdx = 0; imgIdx < nImages; imgIdx++) {
        RectF imgPage = ToRectF(pageInfo->images[imgIdx]->rect);
        fz_image* image = FzGetKeptPageImage(ctx, pageInfo, imgIdx);
        if (image && image->w > 0 && image->h > 0) {
            imgPage = PdfDarkModeClampImagePageRect(imgPage, image->w, image->h);
        } else {
            imgPage = PdfDarkModeCapUnknownImagePageRect(imgPage, pageBounds.dy);
        }
        if (image) {
            fz_drop_image(ctx, image);
        }
        VecAppend(imgPageRects, imgPage);
        VecAppend(imgOnPageRects, imgPage.Intersect(pageBounds));
    }
    // tiles of one sliced illustration are judged as the region they form
    float tileTol = std::max(1.0f, std::min(pageBounds.dx, pageBounds.dy) * 0.005f);
    Vec<int> groupOf;
    Vec<RectF> groupRect;
    DarkLegacyGroupImageTiles(imgOnPageRects, tileTol, groupOf, groupRect);
    Vec<int> groupAppended;
    for (int i = 0; i < len(groupRect); i++) {
        VecAppend(groupAppended, 0);
    }

    for (int imgIdx = 0; imgIdx < nImages; imgIdx++) {
        RectF imgPage = imgPageRects[imgIdx];
        int groupIdx = groupOf[imgIdx];
        RectF imgOnPage = groupRect[groupIdx];
        fz_image* image = FzGetKeptPageImage(ctx, pageInfo, imgIdx);
        float coverage = (imgOnPage.dx * imgOnPage.dy) / pageArea;
        if (PdfDarkModePageDominantImageRecolors(ctx, image, coverage)) {
            // full-bleed backgrounds / scans recolor with the page; artwork
            // that happens to fill the page does not
            if (image) {
                fz_drop_image(ctx, image);
            }
            continue;
        }
        if (PdfDarkModeIsDecorativeStripImage(imgOnPage, pageBounds)) {
            if (image) {
                fz_drop_image(ctx, image);
            }
            continue;
        }
        fz_irect fullDev = fz_round_rect(fz_transform_rect(ToFzRect(imgPage), ctm));
        int fullDx = fullDev.x1 - fullDev.x0;
        int fullDy = fullDev.y1 - fullDev.y0;
        if (fullDx < minDx || fullDy < minDy) {
            if (image) {
                fz_drop_image(ctx, image);
            }
            continue;
        }
        if (!image) {
            continue;
        }
        if (!PdfDarkModeShouldPreserveEmbeddedImageRect(ctx, image, coverage, fullDx, fullDy)) {
            fz_drop_image(ctx, image);
            continue;
        }
        // Wide bboxes often span a layout column; only preserve if clearly a dark painting.
        if (imgOnPage.dx > pageBounds.dx * 0.44f && !PdfDarkModeImageLooksLikeDarkArtwork(ctx, image, coverage)) {
            fz_drop_image(ctx, image);
            continue;
        }
        fz_irect dev = fz_round_rect(fz_transform_rect(ToFzRect(imgOnPage), ctm));
        Rect r(dev.x0, dev.y0, dev.x1 - dev.x0, dev.y1 - dev.y0);
        // tiles of one sliced illustration share a region - append it once
        if (!r.IsEmpty() && !groupAppended[groupIdx]) {
            groupAppended[groupIdx] = 1;
            VecAppend(pageInfo->darkLegacySkipDevAbs, r);
            float bottom = imgOnPage.y + imgOnPage.dy;
            pageInfo->darkLegacyArtworkPageBottom = std::max(bottom, pageInfo->darkLegacyArtworkPageBottom);
        }
        if (image) {
            fz_drop_image(ctx, image);
        }
    }
    // Keep the main artwork so smaller ornaments do not leave recolored gaps.
    if (PdfDarkModeKeepLargestRect(pageInfo->darkLegacySkipDevAbs)) {
        pageInfo->darkLegacyArtworkPageBottom = 0.f;
    }
}

void EngineMupdf::GetBitmapRecolorSkipRects(int pageNo, float zoom, int rotation, const RectF& renderPageRect,
                                            Size bmpSize, Vec<Rect>& skipRects) {
    VecClear(skipRects);
    if (renderPageRect.IsEmpty() || bmpSize.dx <= 0 || bmpSize.dy <= 0) {
        return;
    }
    // Everything below runs pages through mupdf (FzCollectImagesFromPageContent
    // and, via FzGetKeptPageImage, stext) and mutates shared FzPageInfo state,
    // so it must hold the same locks as every other page-running path. Several
    // render threads render tiles of the same document at once; without this,
    // two of them ran fz_run_page on one fz_document concurrently and corrupted
    // the shared content-stream filter state (crash in next_endstream/memcpy).
    // docLock as well: running a page reads its annotations, which a concurrent
    // annotation edit on the UI thread frees
    PageRenderScope pageScope(this);
    ScopedRecursiveMutex docScope(&docLock);

    FzPageInfo* pageInfo = GetFzPageInfoLocked(pageScope, LocationFromPageNo(pageNo), false, nullptr);
    if (!pageInfo || !pageInfo->page) {
        return;
    }
    // only called when the recolor pass wants to preserve images, so always
    // worth collecting content-stream images the text extractor didn't see
    if (!pageInfo->contentImagesCollected) {
        fz_context* ctx = Ctx();
        FzCollectImagesFromPageContent(ctx, pageNo, pageInfo, pageInfo->page, nullptr);
        pageInfo->contentImagesCollected = true;
        pageInfo->darkLegacySkipHash = 0;
    }
    if (len(pageInfo->images) == 0) {
        return;
    }

    u32 hash = DarkLegacySkipHash(pageInfo, zoom, rotation);
    if (pageInfo->darkLegacySkipHash != hash || pageInfo->darkLegacySkipZoom != zoom ||
        pageInfo->darkLegacySkipRotation != rotation) {
        BuildPageDarkLegacySkipRects(this, pageInfo, zoom, rotation, hash);
    }

    // Text/layout tiles below the artwork band always recolor uniformly.
    if (pageInfo->darkLegacyArtworkPageBottom > 0.f && renderPageRect.y >= pageInfo->darkLegacyArtworkPageBottom) {
        return;
    }

    fz_page* page = pageInfo->page;
    fz_rect pRect = ToFzRect(renderPageRect);
    fz_matrix ctm = viewctm(page, zoom, rotation);
    fz_irect ibounds = fz_round_rect(fz_transform_rect(pRect, ctm));

    Rect tileAbs(ibounds.x0, ibounds.y0, ibounds.x1 - ibounds.x0, ibounds.y1 - ibounds.y0);
    for (Rect& skipAbs : pageInfo->darkLegacySkipDevAbs) {
        Rect clipped = skipAbs.Intersect(tileAbs);
        if (clipped.IsEmpty()) {
            continue;
        }
        Rect local(clipped.x - ibounds.x0, clipped.y - ibounds.y0, clipped.dx, clipped.dy);
        local.Inflate(3, 3);
        local = local.Intersect(Rect(0, 0, bmpSize.dx, bmpSize.dy));
        if (!local.IsEmpty()) {
            VecAppend(skipRects, local);
        }
    }
}

bool EngineMupdf::CadEnhanceActive() const {
    if (!pdfdoc) {
        return false;
    }
    CadDetectResult detect;
    detect.enable = cadDetectEnable;
    detect.score = cadDetectScore;
    return CadEnhanceEnabledForEngine(detect, cadEnhanceOverride);
}

// Analyze the document once for CAD/engineering-drawing content. Caller must
// hold docLock (or own the document exclusively, as during FinishLoading).
void EngineMupdf::RunCadDetection() {
    if (!pdfdoc || cadDetectDone) {
        return;
    }
    CadDetectResult res = DetectCadPdf(Ctx(), pdfdoc);
    cadDetectEnable = res.enable;
    cadDetectScore = res.score;
    cadRasterDominant = res.rasterDominant;
    cadHairlineVector = res.hairlineVector;
    cadDetectDone = true;
    if (cadDetectEnable) {
        logf("CAD enhance detect: score=%d reason=%s raster=%d hairline=%d lineWeightLevel=%d\n", cadDetectScore,
             Str(CadEnhanceReasonName(res.reason)), (int)cadRasterDominant, (int)cadHairlineVector,
             GetLineWeightLevel());
    } else if (cadDetectScore >= 30) {
        logf("CAD enhance not enabled: score=%d hairline=%d (auto threshold 60, or metadata+45)\n", cadDetectScore,
             (int)cadHairlineVector);
    }
}

// First toggle flips away from the current effective state; after that it
// alternates between forced on and forced off.
void EngineMupdf::ToggleCadEnhanceOverride() {
    if (cadEnhanceOverride == CadEnhanceOverride::Unset) {
        cadEnhanceOverride = CadEnhanceActive() ? CadEnhanceOverride::ForceOff : CadEnhanceOverride::ForceOn;
    } else if (cadEnhanceOverride == CadEnhanceOverride::ForceOn) {
        cadEnhanceOverride = CadEnhanceOverride::ForceOff;
    } else if (cadEnhanceOverride == CadEnhanceOverride::ForceOff) {
        cadEnhanceOverride = CadEnhanceOverride::ForceOn;
    }
}

// Transparent backdrop: leave unpainted samples at alpha 0 so the canvas
// checkerboard (CmdToggleTransparencyGrid) shows through (issue #1809).
// A reflowable page gets its background from CSS, as a rectangle that can end
// inside the bitmap's last pixel column or row. Starting from that color keeps
// a white line from showing along the page's edge (#6610).
static void ClearRenderedPagePixmap(fz_context* ctx, fz_pixmap* pix, const RenderPageArgs& args, Color pageBg) {
    if (args.transparentBackdrop) {
        fz_clear_pixmap(ctx, pix);
        return;
    }
    fz_clear_pixmap_with_value(ctx, pix, 0xff);
    if (pageBg == kColWhite) {
        return;
    }

    u8 r, g, b;
    UnpackColor(pageBg, r, g, b);
    // BGRA without row padding, see NewRenderTarget()
    u8* px = pix->samples;
    u8* end = px + (size_t)pix->w * (size_t)pix->h * 4;
    for (; px < end; px += 4) {
        px[0] = b;
        px[1] = g;
        px[2] = r;
    }
}

static void MarkTransparentBackdropPixmap(Pixmap* pixmap, bool transparentBackdrop) {
    if (pixmap && transparentBackdrop) {
        pixmap->hasAlpha = true;
        pixmap->premultiplied = true;
    }
}

// An aborted run stops between a clip push and its pop, so the draw device's
// stack is unbalanced and fz_close_device throws. The pixmap is discarded
// anyway; skip closing so nothing is reported.
static bool RenderAborted(fz_cookie* cookie) {
    return cookie && cookie->abort;
}

// An aborted run stops between a clip push and its pop, so the draw device
// can't be closed ("items left on stack"). Unhook close on it and on the
// wrappers that forward to it, so dropping them doesn't warn either.
static void UnhookAbortedDevices(fz_device* drawDev, fz_device* outer) {
    fz_device* devs[] = {drawDev, outer};
    for (fz_device* d : devs) {
        if (d) {
            d->close_device = nullptr;
        }
    }
}

Pixmap* EngineMupdf::RenderPage(RenderPageArgs& args) {
    auto* ctx = Ctx();
    auto pageNo = args.pageNo;
    Location loc = args.loc.IsValid() ? args.loc : LocationFromPageNo(pageNo);

    fz_cookie* fzcookie = nullptr;
    FitzAbortCookie* cookie = nullptr;
    if (args.cookie_out) {
        cookie = new FitzAbortCookie();
        *args.cookie_out = cookie;
        fzcookie = (fz_cookie*)cookie->GetData();
    }

    // quick first: the display list built below lets the full load extract
    // the text from it instead of running the page again
    FzPageInfo* pageInfo = GetFzPageInfo(loc, true, fzcookie);
    if (!pageInfo) {
        return nullptr;
    }
    // Do not keep pageInfo->page across the gap before renderLock: theme
    // restyle (ApplyReflowThemeCss) drops fz_page under that lock.
    fz_page* page = pageInfo->page;
    if (!page) {
        return nullptr;
    }

    // AA level is per-thread-context state since Ctx() clones; no lock needed.
    // Print renders at printer DPI where AA edge grays only get halftoned into
    // jagged edges (#6384).
    if (disableAntiAlias || args.target == RenderTarget::Print) {
        fz_set_aa_level(ctx, 0);
    } else {
        // 8 seems to be the default
        fz_set_aa_level(ctx, 8);
    }

    auto* pageRect = args.pageRect;
    auto zoom = args.zoom;
    auto rotation = args.rotation;

    int lineWeightLevel = args.target == RenderTarget::View ? GetLineWeightLevel() : 10;
    // The CAD minimum can exceed one pixel when zoomed out. Keep level 1
    // pixel-aligned while still applying CAD color enhancement.
    CadMinLineWidthScope cadMinLineWidth(ctx, zoom, lineWeightLevel != 1 && CadEnhanceActive(), cadHairlineVector);

    // The "View" rendering (no Print, no hideAnnotations) is what
    // fz_new_display_list_from_page produces; safe to cache and re-run lock-free.
    bool useCache = (args.target == RenderTarget::View) && !hideAnnotations;
    // the annotation being edited in place is left out; the cached list has it
    pdf_annot* skipAnnot = nullptr;

    fz_rect pRect;
    fz_matrix ctm;
    fz_irect ibounds;
    fz_display_list* keptList = nullptr;

    {
        // Hold per-page lock while we touch the page (bounds, optional list build).
        // docLock too: building the list runs the page *and its annotations*, and
        // an annotation edit on the UI thread (pdf_create_annot / pdf_update_annot,
        // which hold docLock) frees the pdf objects we'd be reading -- crash in
        // pdf_annot_flags on a freed annot dict.
        ScopedMutex cs(&renderLock);
        ScopedRecursiveMutex docScope(&docLock);

        page = pageInfo->page;
        if (!page) {
            return nullptr;
        }

        pRect = ToFzRect(pageRect ? *pageRect : pageInfo->mediabox);
        ctm = viewctm(page, zoom, rotation);
        ibounds = fz_round_rect(fz_transform_rect(pRect, ctm));

        if (editedAnnot && args.target == RenderTarget::View && pdf_annot_page(ctx, editedAnnot) == (pdf_page*)page) {
            skipAnnot = editedAnnot;
            useCache = false;
        }
        if (useCache) {
            keptList = GetOrBuildPageDisplayList(pageInfo, ctx);
        }
    }

    // the text and links of the page, loaded here, on the render thread, so
    // the UI thread finds them ready
    if (!GetFzPageInfo(loc, false, fzcookie)) {
        fz_drop_display_list(ctx, keptList);
        return nullptr;
    }

    PageRenderTarget target;
    // a transparent backdrop is never palettized
    bool expectPalette = !args.transparentBackdrop && AtomicIntGet(&renderPalettized) != 0;
    RenderBuffer bufKind = expectPalette ? RenderBuffer::Plain : RenderBuffer::Dib;
    bool palettized = false;
    if (!NewRenderTarget(ctx, ibounds, bufKind, target)) {
        fz_drop_display_list(ctx, keptList);
        return nullptr;
    }
    fz_device* dev = nullptr;
    Pixmap* pixmap = nullptr;

    fz_var(dev);
    fz_var(target);
    fz_var(pixmap);

    if (keptList) {
        // Display-list replay still decodes shared images (JBIG2 etc.) under
        // the hood, and mupdf's image store races on concurrent decode of the
        // same image -- crashes seen in template_image_compose_opt with use-
        // after-free. Hold renderLock to serialize.
        ScopedMutex rls(&renderLock);
        fz_try(ctx) {
            ClearRenderedPagePixmap(ctx, target.fz, args, ebookPageBg);
            dev = fz_new_draw_device(ctx, ctm, target.fz);
            fz_device* drawDev = dev;
            if (disableAntiAlias) {
                fz_enable_device_hints(ctx, dev, FZ_DONT_INTERPOLATE_IMAGES);
            }
            if (CadEnhanceActive()) {
                dev = PdfCadEnhanceWrapDevice(ctx, dev);
            }
            if (lineWeightLevel < 10) {
                dev = PdfLineWeightWrapDevice(ctx, dev, &ctm.a, lineWeightLevel);
            }
            fz_run_display_list(ctx, keptList, dev, fz_identity, pRect, fzcookie);
            if (RenderAborted(fzcookie)) {
                UnhookAbortedDevices(drawDev, dev);
            } else {
                fz_close_device(ctx, dev);
                if (CadEnhanceActive() && cadRasterDominant) {
                    PdfCadEnhancePixmap(ctx, target.fz, zoom, true);
                }
                pixmap = FinishRenderTarget(ctx, target, args.transparentBackdrop, &palettized);
                if (!args.transparentBackdrop) {
                    AtomicIntSet(&renderPalettized, palettized ? 1 : 0);
                }
                MarkTransparentBackdropPixmap(pixmap, args.transparentBackdrop);
            }
        }
        fz_always(ctx) {
            if (dev) {
                fz_drop_device(ctx, dev);
            }
            FreeRenderTarget(ctx, target);
            fz_drop_display_list(ctx, keptList);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            FreePixmap(pixmap);
            return {};
        }
        return pixmap;
    }

    // Fallback: Print or hideAnnotations (each needs different content/usage,
    // not what the cached display list captured), or display-list construction
    // failed. Run the page directly; docLock as for the list build above.
    ScopedMutex cs(&renderLock);
    ScopedRecursiveMutex docScope(&docLock);

    page = pageInfo->page;
    if (!page) {
        FreeRenderTarget(ctx, target);
        return nullptr;
    }

    Str usage = (args.target == RenderTarget::Print) ? StrL("Print") : StrL("View");
    const char* usageZ = CStrTemp(usage);

    pdf_page* pdfpage = nullptr;
    fz_device* drawDev = nullptr;
    fz_var(pdfpage);
    fz_var(drawDev);
    if (pdfdoc) {
        fz_try(ctx) {
            pdfpage = pdf_page_from_fz_page(ctx, page);
            ClearRenderedPagePixmap(ctx, target.fz, args, ebookPageBg);
            dev = fz_new_draw_device(ctx, ctm, target.fz);
            drawDev = dev;
            if (disableAntiAlias) {
                fz_enable_device_hints(ctx, dev, FZ_DONT_INTERPOLATE_IMAGES);
            }
            if (lineWeightLevel < 10) {
                dev = PdfLineWeightWrapDevice(ctx, dev, &ctm.a, lineWeightLevel);
            }
            if (hideAnnotations) {
                pdf_run_page_contents_with_usage(ctx, pdfpage, dev, fz_identity, usageZ, fzcookie);
                pdf_run_page_widgets_with_usage(ctx, pdfpage, dev, fz_identity, usageZ, fzcookie);
            } else if (skipAnnot) {
                pdf_run_page_contents_with_usage(ctx, pdfpage, dev, fz_identity, usageZ, fzcookie);
                for (pdf_annot* a = pdf_first_annot(ctx, pdfpage); a; a = pdf_next_annot(ctx, a)) {
                    if (a != skipAnnot) {
                        pdf_run_annot(ctx, a, dev, fz_identity, fzcookie);
                    }
                }
                pdf_run_page_widgets_with_usage(ctx, pdfpage, dev, fz_identity, usageZ, fzcookie);
            } else {
                pdf_run_page_with_usage(ctx, pdfpage, dev, fz_identity, usageZ, fzcookie);
            }
            if (RenderAborted(fzcookie)) {
                UnhookAbortedDevices(drawDev, dev == drawDev ? nullptr : dev);
            } else {
                fz_close_device(ctx, dev);
                if (CadEnhanceActive() && cadRasterDominant) {
                    PdfCadEnhancePixmap(ctx, target.fz, zoom, true);
                }
                pixmap = FinishRenderTarget(ctx, target, args.transparentBackdrop, &palettized);
                if (!args.transparentBackdrop) {
                    AtomicIntSet(&renderPalettized, palettized ? 1 : 0);
                }
                MarkTransparentBackdropPixmap(pixmap, args.transparentBackdrop);
            }
        }
        fz_always(ctx) {
            if (dev) {
                fz_drop_device(ctx, dev);
            }
            FreeRenderTarget(ctx, target);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            FreePixmap(pixmap);
            return {};
        }
    } else {
        fz_try(ctx) {
            ClearRenderedPagePixmap(ctx, target.fz, args, ebookPageBg);
            dev = fz_new_draw_device(ctx, ctm, target.fz);
            if (disableAntiAlias) {
                fz_enable_device_hints(ctx, dev, FZ_DONT_INTERPOLATE_IMAGES);
            }
            fz_run_page_contents(ctx, page, dev, fz_identity, fzcookie);
            if (!RenderAborted(fzcookie)) {
                fz_close_device(ctx, dev);
                pixmap = FinishRenderTarget(ctx, target, args.transparentBackdrop, &palettized);
                if (!args.transparentBackdrop) {
                    AtomicIntSet(&renderPalettized, palettized ? 1 : 0);
                }
                MarkTransparentBackdropPixmap(pixmap, args.transparentBackdrop);
            }
        }
        fz_always(ctx) {
            if (dev) {
                fz_drop_device(ctx, dev);
            }
            FreeRenderTarget(ctx, target);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            FreePixmap(pixmap);
            return {};
        }
    }

    return pixmap;
}

// don't delete the result
IPageElement* EngineMupdf::GetElementAtPos(int pageNo, PointF pt) {
    // iterate under pagesLock: render threads append to pageInfo->images
    if (!pagesLock.TryLock()) {
        return nullptr;
    }
    FzPageInfo* pageInfo = GetFzPageInfoCanFail(pageNo);
    IPageElement* res = FzGetElementAtPos(pageInfo, pt);
    pagesLock.Unlock();
    return res;
}

// GetElementAtPos uses TryLock and returns null while text extraction (started
// by the mouse-move that precedes a click) holds the page lock. Callers that
// must not miss the element wait instead.
IPageElement* EngineMupdfElementAtPosWait(EngineBase* engine, int pageNo, PointF pt) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    if (!epdf) {
        return nullptr;
    }
    ScopedRecursiveMutex scope(&epdf->pagesLock);
    FzPageInfo* pageInfo = epdf->GetFzPageInfo(pageNo, true, nullptr);
    return FzGetElementAtPos(pageInfo, pt);
}

Vec<IPageElement*> EngineMupdf::GetElements(int pageNo) {
    ScopedRecursiveMutex scope(&pagesLock);
    auto* pageInfo = GetFzPageInfoFast(pageNo);
    if (!pageInfo) {
        return Vec<IPageElement*>();
    }

    BuildElementsInfo(pageInfo);
    return pageInfo->allElements;
}

// The UI thread draws link boxes from here on every repaint, and pagesLock can
// be held for the length of an image decode by a render thread that is itself
// queued on renderLock. Skip the decoration for this paint rather than freeze
// the window; the next repaint draws it.
bool EngineMupdf::TryGetElements(int pageNo, Vec<IPageElement*>* out) {
    *out = Vec<IPageElement*>();
    if (!pagesLock.TryLock()) {
        return false;
    }
    ReportIf(pageNo < 1 || pageNo > pageCount);
    if (pageNo >= 1 && pageNo <= pageCount) {
        FzPageInfo* pageInfo = PageInfoByPageNo(pageNo);
        if (pageInfo && pageInfo->page && pageInfo->fullyLoaded) {
            BuildElementsInfo(pageInfo);
            *out = pageInfo->allElements;
        }
    }
    pagesLock.Unlock();
    return true;
}

// resolves a PageDestinationMupdf lazily: for a chaptered doc, dest->loc is
// only {chapter, 0} until now (see NewPageDestinationMupdf); finish the
// resolve here, laying out the target chapter, and cache the result on dest
Location EngineMupdf::ResolveDest(IPageDestination* dest) {
    if (!dest) {
        return kInvalidLocation;
    }
    if (dest->GetKind() != kindDestinationMupdf) {
        return EngineBase::ResolveDest(dest);
    }
    auto* d = (PageDestinationMupdf*)dest;
    if (d->loc.IsValid()) {
        return d->loc;
    }
    Str uri = d->outline ? Str(d->outline->uri) : (d->link ? Str(d->link->uri) : Str{});
    if (len(uri) == 0) {
        return kInvalidLocation;
    }
    auto* ctx = Ctx();
    fz_link_dest ldest{};
    fz_var(ldest);
    bool ok = false;
    fz_var(ok);
    {
        ScopedRecursiveMutex scope(&docLock);
        fz_try(ctx) {
            ldest = fz_resolve_link_dest(ctx, _doc, CStrTemp(uri));
            ok = true;
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            logf("EngineMupdf::ResolveDest: fz_resolve_link_dest() for '%s' failed\n", uri);
        }
    }
    if (!ok || ldest.loc.chapter < 0) {
        return kInvalidLocation;
    }
    Location loc{ldest.loc.chapter + 1, ldest.loc.page + 1};
    LayOutChapter(loc.chapter);
    loc = ClampLocation(loc);

    RectF r;
    float zoom = 0.f;
    DestFromFzLinkDest(ldest, &r, &zoom);
    d->destX = r.x;
    d->destY = r.y;
    d->destW = r.dx;
    d->destH = r.dy;
    d->destZoom = zoom;
    d->hasResolvedCoords = true;
    d->loc = loc;
    d->pageNo = PageNoFromLocation(loc);
    return loc;
}

static void HandleLinkMupdf(EngineMupdf* e, IPageDestination* dest, ILinkHandler* linkHandler) {
    ReportIf(kindDestinationMupdf != dest->GetKind());
    PageDestinationMupdf* link = (PageDestinationMupdf*)dest;
    if (!link->outline && !link->link) {
        ReportIf(true);
        return;
    }
    Str uri = link->outline ? Str(link->outline->uri) : Str(link->link->uri);
    if (len(uri) == 0) {
        return;
    }
    if (IsExternalLink(uri)) {
        linkHandler->LaunchURL(uri);
        return;
    }

    Location loc = e->ResolveDest(dest);
    if (!loc.IsValid()) {
        TempStr localPath;
        Str localFragment;
        if (IsMupdfLocalFileLink(uri, &localPath, &localFragment)) {
            PageDestinationFile fileDest(localPath, localFragment);
            linkHandler->GotoLink(&fileDest);
        }
        return;
    }

    // Adobe /Fit, /FitH, /FitV, /FitB*, /XYZ, /FitR → zoom modes + scroll (issue #5828)
    int pageNo = e->PageNoFromLocation(loc);
    RectF r{link->destX, link->destY, link->destW, link->destH};
    linkHandler->ScrollTo(pageNo, r, link->destZoom);
    if (link->markPageNo > 0) {
        linkHandler->MarkDestination(link->markPageNo, link->markRect);
    }
}

bool EngineMupdf::HandleLink(IPageDestination* dest, ILinkHandler* linkHandler) {
    if (!dest || !linkHandler) {
        return false;
    }
    Kind k = dest->GetKind();
    if (k == kindDestinationMupdf) {
        HandleLinkMupdf(this, dest, linkHandler);
        return true;
    }
    linkHandler->GotoLink(dest);
    return true;
}

RenderedBitmap* EngineMupdf::GetImageForPageElement(IPageElement* ipel) {
#if OS_WIN
    ReportIf(kindPageElementImage != ipel->GetKind());
    auto* pel = (PageElementImage*)ipel;
    auto r = pel->rect;
    int pageNo = pel->loc.IsValid() ? PageNoFromLocation(pel->loc) : pel->pageNo;
    int imageID = pel->imageID;
    return GetPageImage(pageNo, r, imageID);
#else
    (void)ipel;
    return nullptr;
#endif
}

// PDF-embedded CMYK JPEG uses PDF polarity (0 = no ink). A standalone JPEG
// uses the Adobe/Photoshop convention (0 = full ink). Dumping the DCT stream
// as a .jpg therefore looks inverted. Re-encode from the decoded pixmap with
// invert_cmyk so Save Image keeps CMYK and displays correctly.
static Str StandaloneJpegFromPdfCmykImage(fz_context* ctx, fz_image* image) {
    fz_pixmap* pix = nullptr;
    fz_pixmap* deviceCmyk = nullptr;
    fz_buffer* buf = nullptr;
    Str result;
    fz_var(pix);
    fz_var(deviceCmyk);
    fz_var(buf);

    fz_try(ctx) {
        pix = fz_get_pixmap_from_image(ctx, image, nullptr, nullptr, nullptr, nullptr);
        if (pix && pix->colorspace && fz_colorspace_is_cmyk(ctx, pix->colorspace) && !pix->alpha && pix->s == 0) {
            fz_pixmap* src = pix;
            if (pix->colorspace != fz_device_cmyk(ctx)) {
                deviceCmyk =
                    fz_convert_pixmap(ctx, pix, fz_device_cmyk(ctx), nullptr, nullptr, fz_default_color_params, 1);
                src = deviceCmyk;
            }
            if (src) {
                buf = fz_new_buffer_from_pixmap_as_jpeg(ctx, src, fz_default_color_params, 95, 1);
                unsigned char* data = nullptr;
                size_t n = fz_buffer_storage(ctx, buf, &data);
                if (data && n > 0 && n <= (size_t)INT_MAX) {
                    result = str::Dup(Str((char*)data, (int)n));
                }
            }
        }
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, buf);
        fz_drop_pixmap(ctx, deviceCmyk);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        str::Free(result);
        result = {};
    }
    return result;
}

// JPEG/PNG/GIF/BMP/TIFF streams that are already a complete file. Flate-raw
// samples, JPEG2000, JBIG2, and images with a decode/mask are not. CMYK JPEG
// is re-encoded (see StandaloneJpegFromPdfCmykImage).
static Str ImageFileData(fz_context* ctx, fz_image* image, fz_matrix imgCtm) {
    // A transformed image must be saved from its reoriented bitmap.
    if (imgCtm.a <= 0 || imgCtm.d <= 0 || imgCtm.b != 0 || imgCtm.c != 0) {
        return {};
    }
    fz_compressed_buffer* cbuf = fz_compressed_image_buffer(ctx, image);
    if (!cbuf || !cbuf->buffer) {
        return {};
    }
    int type = cbuf->params.type;
    if (image->use_colorkey || image->mask) {
        return {};
    }
    if (type == FZ_IMAGE_JPEG && image->n == 4) {
        return StandaloneJpegFromPdfCmykImage(ctx, image);
    }
    if (image->use_decode) {
        return {};
    }
    if (type != FZ_IMAGE_JPEG && type != FZ_IMAGE_PNG && type != FZ_IMAGE_GIF && type != FZ_IMAGE_BMP &&
        type != FZ_IMAGE_TIFF && type != FZ_IMAGE_WEBP) {
        return {};
    }
    unsigned char* data = nullptr;
    size_t n = fz_buffer_storage(ctx, cbuf->buffer, &data);
    if (!data || n == 0 || n > (size_t)INT_MAX) {
        return {};
    }
    return str::Dup(Str((char*)data, (int)n));
}

Str EngineMupdf::GetImageDataForPageElement(IPageElement* ipel) {
    if (!ipel || ipel->GetKind() != kindPageElementImage) {
        return {};
    }
    auto* pel = (PageElementImage*)ipel;
    Location loc = pel->loc.IsValid() ? pel->loc : LocationFromPageNo(pel->pageNo);
    FzPageInfo* pageInfo = GetFzPageInfo(loc, false);
    if (!pageInfo || !pageInfo->page) {
        return {};
    }
    auto* ctx = Ctx();
    ScopedMutex renderScope(&renderLock);
    ScopedRecursiveMutex scope(&docLock);
    fz_matrix imgCtm = fz_identity;
    fz_image* image = FzFindImageAtIdx(ctx, pageInfo, pel->imageID, &imgCtm);
    if (!image) {
        return {};
    }
    Str res = ImageFileData(ctx, image, imgCtm);
    fz_drop_image(ctx, image);
    return res;
}

bool EngineMupdf::BenchLoadPage(int pageNo) {
    return GetFzPageInfo(pageNo, false) != nullptr;
}

fz_matrix EngineMupdf::viewctm(int pageNo, float zoom, int rotation) {
    const fz_rect tmpRc = ToFzRect(PageMediabox(pageNo));
    return FzCreateViewCtm(tmpRc, zoom, rotation);
}

fz_matrix EngineMupdf::viewctm(fz_page* page, float zoom, int rotation) const {
    auto* ctx = Ctx();

    fz_rect bounds;
    fz_var(bounds);
    fz_try(ctx) {
        bounds = fz_bound_page(ctx, page);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        bounds = {};
    }
    if (fz_is_empty_rect(bounds)) {
        bounds = {0, 0, 612, 792};
    }
    return FzCreateViewCtm(bounds, zoom, rotation);
}

// True for the flips and 90-degree rotations a cm matrix can apply to an
// image; anything else (skew, arbitrary angle) is left in stored orientation.
static bool FzIsOrthogonal(fz_matrix m) {
    bool axisAligned = m.b == 0 && m.c == 0 && m.a != 0 && m.d != 0;
    bool rotated = m.a == 0 && m.d == 0 && m.b != 0 && m.c != 0;
    return axisAligned || rotated;
}

// Returns the pixmap turned the way ctm draws it on the page (#6214), or
// nullptr when it's already upright. Samples are copied, not resampled.
//
//   stored          ctm = [w 0 0 -h x y]      ctm = [0 h -w 0 x y]
//   +-----+         +-----+                   +---+
//   |A   B|   =>    |C   D|    (v-flip)       |B D|  (90 deg ccw)
//   |C   D|         |A   B|                   |A C|
//   +-----+         +-----+                   +---+
static fz_pixmap* FzOrientPixmap(fz_context* ctx, fz_pixmap* src, fz_matrix ctm) {
    if (!FzIsOrthogonal(ctm)) {
        return nullptr;
    }
    bool rotated = ctm.a == 0;
    if (!rotated && ctm.a > 0 && ctm.d > 0) {
        return nullptr;
    }
    int w = src->w;
    int h = src->h;
    int dstW = rotated ? h : w;
    int dstH = rotated ? w : h;
    fz_pixmap* dst = fz_new_pixmap(ctx, src->colorspace, dstW, dstH, src->seps, src->alpha);
    dst->xres = src->xres;
    dst->yres = src->yres;
    int n = src->n;
    for (int sy = 0; sy < h; sy++) {
        const u8* sp = src->samples + ((size_t)sy * src->stride);
        for (int sx = 0; sx < w; sx++) {
            int dx, dy;
            if (rotated) {
                // unit (u, v) lands at (c*v + e, b*u + f): x follows the row, y the column
                dx = ctm.c > 0 ? sy : h - 1 - sy;
                dy = ctm.b > 0 ? sx : w - 1 - sx;
            } else {
                dx = ctm.a > 0 ? sx : w - 1 - sx;
                dy = ctm.d > 0 ? sy : h - 1 - sy;
            }
            u8* dp = dst->samples + ((size_t)dy * dst->stride) + ((size_t)dx * n);
            memcpy(dp, sp + ((size_t)sx * n), n);
        }
    }
    return dst;
}

// Owned pixmap in the orientation the page draws the image. Caller drops it.
static fz_pixmap* FzLoadOrientedImage(EngineMupdf* engine, int pageNo, RectF rect, int imageIdx) {
    auto* ctx = engine->Ctx();

    FzPageInfo* pageInfo = engine->GetFzPageInfo(pageNo, false);
    if (!pageInfo || !pageInfo->page) {
        return nullptr;
    }
    const auto& images = pageInfo->images;
    bool outOfBounds = imageIdx < 0 || imageIdx >= len(images);
    ReportIf(outOfBounds);
    if (outOfBounds) {
        return nullptr;
    }
    fz_rect imgRect = images[imageIdx]->rect;
    bool badRect = ToRectF(imgRect) != rect;
    ReportIf(badRect);
    if (badRect) {
        return nullptr;
    }

    ScopedMutex renderScope(&engine->renderLock);
    ScopedRecursiveMutex scope(&engine->docLock);

    fz_matrix imgCtm = fz_identity;
    fz_image* image = FzFindImageAtIdx(ctx, pageInfo, imageIdx, &imgCtm);
    // can happen when the file becomes unreadable (e.g. network drive read errors)
    if (!image) {
        return nullptr;
    }

    fz_pixmap* pixmap = nullptr;
    fz_pixmap* mask = nullptr;
    fz_pixmap* oriented = nullptr;
    fz_var(pixmap);
    fz_var(mask);
    fz_var(oriented);

    fz_try(ctx) {
        pixmap = fz_get_pixmap_from_image(ctx, image, nullptr, nullptr, nullptr, nullptr);
        // Match `extract -r`: normalize embedded images to RGB before creating
        // a Windows bitmap for copy/save operations.
        if (pixmap && pixmap->colorspace && !fz_colorspace_is_rgb(ctx, pixmap->colorspace)) {
            fz_pixmap* rgb =
                fz_convert_pixmap(ctx, pixmap, fz_device_rgb(ctx), nullptr, nullptr, fz_default_color_params, 1);
            fz_drop_pixmap(ctx, pixmap);
            pixmap = rgb;
        }
        // The image's visible content can live entirely in its soft mask: the
        // base color image is then solid black and the copy is a black box
        // (issue #1682). The /SMask isn't baked into the color pixmap (it's
        // applied by the interpreter at draw time), so composite it here -- over
        // a white background, matching how the image looks on the (white) page.
        if (image->mask && pixmap && fz_colorspace_is_rgb(ctx, pixmap->colorspace)) {
            mask = fz_get_pixmap_from_image(ctx, image->mask, nullptr, nullptr, nullptr, nullptr);
            if (mask && mask->n == 1) {
                int bw = pixmap->w, bh = pixmap->h, bn = pixmap->n;
                int mw = mask->w, mh = mask->h, mn = mask->n;
                u8* bp = pixmap->samples;
                u8* mp = mask->samples;
                for (int y = 0; y < bh; y++) {
                    int my = (mh == bh) ? y : (int)((i64)y * mh / bh);
                    for (int x = 0; x < bw; x++) {
                        int mx = (mw == bw) ? x : (int)((i64)x * mw / bw);
                        int a = mp[((size_t)my * mask->stride) + ((size_t)mx * mn)]; // smask = alpha
                        u8* px = bp + ((size_t)y * pixmap->stride) + ((size_t)x * bn);
                        for (int k = 0; k < 3; k++) {
                            px[k] = (u8)(((px[k] * a) + (255 * (255 - a))) / 255);
                        }
                    }
                }
            }
        }
        oriented = FzOrientPixmap(ctx, pixmap, imgCtm);
    }
    fz_always(ctx) {
        fz_drop_pixmap(ctx, mask);
        fz_drop_image(ctx, image);
        if (oriented) {
            fz_drop_pixmap(ctx, pixmap);
            pixmap = nullptr;
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        fz_drop_pixmap(ctx, oriented);
        fz_drop_pixmap(ctx, pixmap);
        oriented = nullptr;
        pixmap = nullptr;
    }
    return oriented ? oriented : pixmap;
}

#if !OS_WIN
// Same pixels Copy Image returns on Windows, without a GDI bitmap.
Pixmap* EngineMupdfPageImagePixmap(EngineBase* engineBase, IPageElement* ipel) {
    EngineMupdf* engine = AsEngineMupdf(engineBase);
    if (!engine || !ipel || ipel->GetKind() != kindPageElementImage) {
        return nullptr;
    }
    auto* pel = (PageElementImage*)ipel;
    int pageNo = pel->loc.IsValid() ? engine->PageNoFromLocation(pel->loc) : pel->pageNo;
    auto* ctx = engine->Ctx();
    fz_pixmap* pix = FzLoadOrientedImage(engine, pageNo, pel->rect, pel->imageID);
    if (!pix) {
        return nullptr;
    }
    Pixmap* res = NewPixmapFromFzPixmap(ctx, pix);
    fz_drop_pixmap(ctx, pix);
    return res;
}
#endif

// The image of a page element as 32bpp BGRA. Off Windows only mupdf engines
// return one (no RenderedBitmap there); others return null.
Pixmap* PageElementImagePixmap(EngineBase* engine, IPageElement* el) {
    if (!engine || !el) {
        return nullptr;
    }
#if OS_WIN
    RenderedBitmap* bmp = engine->GetImageForPageElement(el);
    return PixmapToBgra(PixmapFromRenderedBitmap(bmp));
#else
    return PixmapToBgra(EngineMupdfPageImagePixmap(engine, el));
#endif
}

RenderedBitmap* EngineMupdf::GetPageImage(int pageNo, RectF rect, int imageIdx) {
#if !OS_WIN
    (void)pageNo;
    (void)rect;
    (void)imageIdx;
    return nullptr;
#else
    auto* ctx = Ctx();
    fz_pixmap* pix = FzLoadOrientedImage(this, pageNo, rect, imageIdx);
    if (!pix) {
        return nullptr;
    }

    RenderedBitmap* bmp = nullptr;
    fz_var(bmp);
    fz_try(ctx) {
        bmp = NewRenderedFzPixmap(ctx, pix);
    }
    fz_always(ctx) {
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        // we own bmp if it was already created, so drop it rather than just forgetting it
        delete bmp;
        bmp = nullptr;
    }
    return bmp;
#endif
}

// the image as GetImageForPageElement draws it (oriented as on the page), as
// a PNG. PNG takes only gray and RGB, so CMYK and the rest become RGB.
Str EngineMupdf::GetImagePngForPageElement(IPageElement* ipel) {
    if (!ipel || ipel->GetKind() != kindPageElementImage) {
        return {};
    }
    auto* pel = (PageElementImage*)ipel;
    int pageNo = pel->loc.IsValid() ? PageNoFromLocation(pel->loc) : pel->pageNo;
    auto* ctx = Ctx();
    fz_pixmap* pix = FzLoadOrientedImage(this, pageNo, pel->rect, pel->imageID);
    if (!pix) {
        return {};
    }
    fz_pixmap* rgb = nullptr;
    fz_buffer* buf = nullptr;
    Str res;
    fz_var(rgb);
    fz_var(buf);
    fz_var(res);
    fz_try(ctx) {
        fz_pixmap* src = pix;
        fz_colorspace* cs = fz_pixmap_colorspace(ctx, pix);
        if (!cs || !(fz_colorspace_is_gray(ctx, cs) || fz_colorspace_is_rgb(ctx, cs))) {
            rgb = fz_convert_pixmap(ctx, pix, fz_device_rgb(ctx), nullptr, nullptr, fz_default_color_params, 1);
            src = rgb;
        }
        buf = fz_new_buffer_from_pixmap_as_png(ctx, src, fz_default_color_params);
        unsigned char* data = nullptr;
        size_t n = fz_buffer_storage(ctx, buf, &data);
        if (data && n > 0 && n <= (size_t)INT_MAX) {
            res = str::Dup(Str((char*)data, (int)n));
        }
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, buf);
        fz_drop_pixmap(ctx, rgb);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        str::Free(res);
        res = {};
    }
    return res;
}

static PageText ExtractPageTextLocked(const PageRenderScope& scope, FzPageInfo* pageInfo) {
    EngineMupdf* e = scope.GetEngine();
    if (!e) {
        return {};
    }
    auto* ctx = e->Ctx();
    // callers hold pagesLock + renderLock; docLock is needed too because this
    // runs the whole page, annotations included, and text extraction happens on
    // a background thread while the UI thread can be editing those annotations
    ScopedRecursiveMutex docScope(&e->docLock);
    fz_stext_page* stext = nullptr;
    fz_var(stext);
    fz_stext_options opts = NewTextPageOptions();
    fz_try(ctx) {
        stext = NewStextPage(ctx, pageInfo->page, &opts, nullptr, StextRun::WholePage);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    if (!stext) {
        return {};
    }
    PageText res;
    res.text = FzTextPageToUtf8(stext, &res.coords, &res.quads);
    fz_drop_stext_page(ctx, stext);
    res.nCodepoints = Utf8CodepointCount(res.text);
    return res;
}

PageText EngineMupdf::ExtractPageText(int pageNo) {
    PageRenderScope scope(this);
    FzPageInfo* pageInfo = GetFzPageInfoLocked(scope, LocationFromPageNo(pageNo), true, nullptr);
    if (!pageInfo) {
        return {};
    }
    return ExtractPageTextLocked(scope, pageInfo);
}

bool EngineMupdf::TryExtractPageText(int pageNo, PageText* out) {
    PageRenderScope scope(this, PageLockMode::Try);
    if (!scope.GetEngine() || !docLock.TryLock()) {
        return false;
    }
    defer {
        docLock.Unlock();
    };
    FzPageInfo* pageInfo = GetFzPageInfoLocked(scope, LocationFromPageNo(pageNo), true, nullptr);
    *out = pageInfo ? ExtractPageTextLocked(scope, pageInfo) : PageText{};
    return true;
}

void EngineMupdf::ReleaseTextExtractionThreadContext() {
    ReleasePerThreadContext(this);
}

static void pdf_extract_fonts(fz_context* ctx, pdf_obj* res, Vec<pdf_obj*>& fontList, Vec<pdf_obj*>& resList,
                              int depth) {
    // dedupe/cycle-protect via resList, not pdf_mark_obj: marks mutate shared
    // pdf_obj flags, which races with other threads using marks (and would
    // leave objects marked while locks are dropped between pages)
    if (!res || depth >= 64 || VecContains(resList, res)) {
        return;
    }
    VecAppend(resList, res);

    pdf_obj* fonts = pdf_dict_gets(ctx, res, "Font");
    for (int k = 0; k < pdf_dict_len(ctx, fonts); k++) {
        pdf_obj* font = pdf_resolve_indirect(ctx, pdf_dict_get_val(ctx, fonts, k));
        if (font && !VecContains(fontList, font)) {
            VecAppend(fontList, font);
        }
    }
    // also extract fonts for all XObjects (recursively)
    pdf_obj* xobjs = pdf_dict_gets(ctx, res, "XObject");
    for (int k = 0; k < pdf_dict_len(ctx, xobjs); k++) {
        pdf_obj* xobj = pdf_dict_get_val(ctx, xobjs, k);
        pdf_obj* xres = pdf_dict_gets(ctx, xobj, "Resources");
        pdf_extract_fonts(ctx, xres, fontList, resList, depth + 1);
    }
}

TempStr EngineMupdf::ExtractFontListTemp() {
    if (!pdfdoc) {
        return {};
    }

    Vec<pdf_obj*> fontList;
    Vec<pdf_obj*> resList;

    auto* ctx = Ctx();

    // collect all fonts from all page objects.
    // this runs on a background thread (GetFontsThread) so it must not
    // starve the UI thread: walk raw pdf objects via pdf_lookup_page_obj
    // instead of GetFzPageInfo, which would load and parse every page
    // while holding pagesLock for the duration.
    // renderLock is needed too, not just docLock: we read the same objects
    // the renderer reads when building display lists (page /Resources etc.)
    // and pdf object reads can mutate (pdf_dict_get sorts large dicts,
    // pdf_resolve_indirect lazy-loads), so unserialized overlap with a
    // render makes pages fail with render errors. both locks are released
    // between pages so the UI thread can interleave
    int nPages = PageCount();
    for (int i = 0; i < nPages; i++) {
        ScopedMutex renderScope(&renderLock);
        ScopedRecursiveMutex perPageScope(&docLock);
        fz_try(ctx) {
            pdf_obj* pageObj = pdf_lookup_page_obj(ctx, pdfdoc, i);
            pdf_obj* resources = pdf_dict_gets(ctx, pageObj, "Resources");
            pdf_extract_fonts(ctx, resources, fontList, resList, 0);
            // fonts used by annotation appearance streams
            pdf_obj* annots = pdf_dict_gets(ctx, pageObj, "Annots");
            int nAnnots = pdf_array_len(ctx, annots);
            for (int k = 0; k < nAnnots; k++) {
                pdf_obj* annot = pdf_array_get(ctx, annots, k);
                pdf_obj* ap = pdf_dict_gets(ctx, pdf_dict_gets(ctx, annot, "AP"), "N");
                if (!ap) {
                    continue;
                }
                if (pdf_is_stream(ctx, ap)) {
                    pdf_extract_fonts(ctx, pdf_dict_gets(ctx, ap, "Resources"), fontList, resList, 0);
                } else {
                    // appearance state sub-dictionary
                    for (int j = 0; j < pdf_dict_len(ctx, ap); j++) {
                        pdf_obj* state = pdf_dict_get_val(ctx, ap, j);
                        pdf_extract_fonts(ctx, pdf_dict_gets(ctx, state, "Resources"), fontList, resList, 0);
                    }
                }
            }
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
        }
    }

    // font dicts are also read by the renderer when loading fonts, so
    // serialize with renders here as well
    ScopedMutex renderScope(&renderLock);
    ScopedRecursiveMutex scope(&docLock);

    str::Builder info;
    StrVec fonts;
    for (int i = 0; i < len(fontList); i++) {
        Str name, type, encoding;
        bool embedded = false;
        fz_try(ctx) {
            pdf_obj* font = fontList[i];
            pdf_obj* font2 = pdf_array_get(ctx, pdf_dict_gets(ctx, font, "DescendantFonts"), 0);
            if (!font2) {
                font2 = font;
            }

            name = Str(pdf_to_name(ctx, pdf_dict_getsa(ctx, font2, "BaseFont", "Name")));
            bool needAnonName = len(name) == 0;
            if (needAnonName && font2 != font) {
                name = Str(pdf_to_name(ctx, pdf_dict_getsa(ctx, font, "BaseFont", "Name")));
                needAnonName = len(name) == 0;
            }
            if (needAnonName) {
                name = fmt("<#%d>", pdf_obj_parent_num(ctx, font2));
            }
            embedded = false;
            pdf_obj* desc = pdf_dict_gets(ctx, font2, "FontDescriptor");
            if (desc && (pdf_dict_gets(ctx, desc, "FontFile") || pdf_dict_getsa(ctx, desc, "FontFile2", "FontFile3"))) {
                embedded = true;
            }
            if (embedded && name.len > 7 && name.s[6] == '+') {
                name = Str(name.s + 7, name.len - 7);
            }
            type = Str(pdf_to_name(ctx, pdf_dict_gets(ctx, font, "Subtype")));
            if (font2 != font) {
                Str type2 = Str(pdf_to_name(ctx, pdf_dict_gets(ctx, font2, "Subtype")));
                if (str::Eq(type2, StrL("CIDFontType0"))) {
                    type = StrL("Type1 (CID)");
                } else if (str::Eq(type2, StrL("CIDFontType2"))) {
                    type = StrL("TrueType (CID)");
                }
            }
            if (str::Eq(type, StrL("Type3"))) {
                embedded = pdf_dict_gets(ctx, font2, "CharProcs") != nullptr;
            }

            encoding = Str(pdf_to_name(ctx, pdf_dict_gets(ctx, font, "Encoding")));
            if (str::Eq(encoding, StrL("WinAnsiEncoding"))) {
                encoding = StrL("Ansi");
            } else if (str::Eq(encoding, StrL("MacRomanEncoding"))) {
                encoding = StrL("Roman");
            } else if (str::Eq(encoding, StrL("MacExpertEncoding"))) {
                encoding = StrL("Expert");
            }
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            continue;
        }
        // skip if name/type/encoding pointers are null (pdf_to_name can return
        // nullptr). Empty strings are fine. Do not ReportIf-then-continue with
        // null deref on name.s[0] (would kill GetFontsThread mid-list).
        if (!name.s || !type.s || !encoding.s) {
            continue;
        }

        info.Reset();
#if OS_WIN
        if (name.s[0] < 0 && MultiByteToWideChar(936, MB_ERR_INVALID_CHARS, name.s, -1, nullptr, 0)) {
            TempStr s = strconv::ToMultiByteTemp(name, 936, CP_UTF8);
            info.Append(s);
        } else {
            info.Append(name);
        }
#else
        info.Append(name);
#endif
        if (len(encoding) > 0 || len(type) > 0 || embedded) {
            info.Append(StrL(" ("));
            if (len(type) > 0) {
                info.Append(fmt("%s; ", type));
            }
            if (len(encoding) > 0) {
                info.Append(fmt("%s; ", encoding));
            }
            if (embedded) {
                info.Append(StrL("embedded; "));
            }
            info.RemoveAt(len(info) - 2, 2);
            info.Append(StrL(")"));
        }

        if (len(info) == 0) {
            continue;
        }
        AppendIfNotExists(&fonts, ToStr(info));
    }
    if (len(fonts) == 0) {
        return {};
    }

    SortNatural(&fonts);
    return JoinTemp(&fonts, StrL("\n"));
}

// @gen-start docprop-mupdf
// clang-format off
static SeqStrNum mupdfPropsMap =
    "info:Title\0" "\x02"
    "info:Author\0" "\x04"
    "info:Subject\0" "\x08"
    "info:Producer\0" "\x16"
    "info:Creator\0" "\x0e"
    "info:CreationDate\0" "\x0a"
    "info:ModDate\0" "\x0c"
    "\0";
// clang-format on
// @gen-end docprop-mupdf

TempStr EngineMupdf::GetPropertyTemp(DocProp prop) {
    // Font list walks every page under renderLock+docLock and intentionally
    // drops those locks between pages so the UI/renderer can run. Holding
    // docLock here for the whole call inverts lock order vs render (which
    // takes renderLock then docLock) and can deadlock the background
    // GetFontsThread — Properties dialog stuck on "Getting font information..."
    // or a truncated font list (issue #5853).
    if (prop == DocProp::FontList) {
        return ExtractFontListTemp();
    }

    Str sidecarVal = GetPropValueTemp(epubSidecarProps, prop);
    if (len(sidecarVal) > 0) {
        return str::DupTemp(sidecarVal);
    }

    auto* ctx = Ctx();
    ScopedRecursiveMutex ctxScope(&docLock);

    Str key = SeqStrNumStrByNumber(mupdfPropsMap, (i64)prop);
    if (key) {
        char buf[1024]{};
        int bufSize = dimofi(buf);
        int n = fz_lookup_metadata(ctx, _doc, CStrTemp(key), buf, bufSize);
        if (n > 0) {
            if (n > bufSize) {
                // can be bigger if output truncated
                n = bufSize - 1;
                buf[bufSize - 1] = 0; // not sure if necessary
            }
            return str::DupTemp(Str(buf, (int)((size_t)n - 1)));
        }
    }
    if (!pdfdoc) {
        return {};
    }

    if (prop == DocProp::PdfVersion) {
        int major = pdfdoc->version / 10, minor = pdfdoc->version % 10;
        pdf_crypt* crypt = pdfdoc->crypt;
        if (1 == major && 7 == minor && pdf_crypt_version(ctx, crypt) == 5) {
            if (pdf_crypt_revision(ctx, crypt) == 5) {
                return fmt("%d.%d Adobe Extension Level %d", major, minor, 3);
            }
            if (pdf_crypt_revision(ctx, crypt) == 6) {
                return fmt("%d.%d Adobe Extension Level %d", major, minor, 8);
            }
        }
        return fmt("%d.%d", major, minor);
    }

    if (prop == DocProp::PdfFileStructure) {
        StrVec fstruct;
        if (pdf_to_bool(ctx, pdf_dict_gets(ctx, pdfInfo, "Linearized"))) {
            fstruct.Append(StrL("linearized"));
        }
        if (pdf_to_bool(ctx, pdf_dict_gets(ctx, pdfInfo, "Marked"))) {
            fstruct.Append(StrL("tagged"));
        }
        if (pdf_dict_gets(ctx, pdfInfo, "OutputIntents")) {
            int n = pdf_array_len(ctx, pdf_dict_gets(ctx, pdfInfo, "OutputIntents"));
            for (int i = 0; i < n; i++) {
                pdf_obj* intent = pdf_array_get(ctx, pdf_dict_gets(ctx, pdfInfo, "OutputIntents"), i);
                ReportIf(!str::StartsWith(Str(pdf_to_name(ctx, intent)), StrL("GTS_")));
                const char* intentName = pdf_to_name(ctx, intent);
                fstruct.Append(Str(intentName + 4));
            }
        }
        if (len(fstruct) == 0) {
            return {};
        }
        return JoinTemp(&fstruct, StrL(","));
    }

    if (prop == DocProp::UnsupportedFeatures) {
        if (pdf_to_bool(ctx, pdf_dict_gets(ctx, pdfInfo, "Unsupported_XFA"))) {
            return StrL("XFA");
        }
        return {};
    }

    Str pdfPropName = PdfInfoKeyFromProp(prop);
    if (len(pdfPropName) == 0) {
        return {};
    }

    // _info is guaranteed not to contain any indirect references,
    // so no need for docLock
    pdf_obj* obj = pdf_dict_gets(ctx, pdfInfo, pdfPropName.s);
    if (!obj) {
        return {};
    }
    TempWStr ws = PdfToWStrTemp(ctx, obj);
    PdfCleanStringInPlace(ws);
    return ToUtf8Temp(ws);
};

static TempStr LookupMetadataTemp(fz_context* ctx, fz_document* doc, Str key) {
    char buf[1024]{};
    int n = fz_lookup_metadata(ctx, doc, CStrTemp(key), buf, dimofi(buf));
    if (n <= 0) {
        return {};
    }
    if (n > dimofi(buf)) {
        n = dimofi(buf) - 1;
        buf[n] = 0;
    }
    return str::DupTemp(Str(buf, (int)((size_t)n - 1)));
}

// A signed AcroForm field can have no page widget. pdf_count_signatures()
// counts only widgets and would miss such documents entirely (#6816).
static void OnSigFieldArrive(fz_context* ctx, pdf_obj* node, void* arg, pdf_obj** values) {
    pdf_obj* ft = values && values[0] ? values[0] : pdf_dict_get_inheritable(ctx, node, PDF_NAME(FT));
    if (ft && pdf_name_eq(ctx, ft, PDF_NAME(Sig))) {
        auto* fields = (Vec<pdf_obj*>*)arg;
        VecAppend(*fields, pdf_keep_obj(ctx, node));
    }
}

static void CollectSignatureFields(fz_context* ctx, pdf_document* pdfdoc, Vec<pdf_obj*>& fields) {
    pdf_obj* formFields = pdf_dict_getp(ctx, pdf_trailer(ctx, pdfdoc), "Root/AcroForm/Fields");
    pdf_obj* ftName[2] = {PDF_NAME(FT), nullptr};
    pdf_obj* ftVal = nullptr;
    pdf_walk_tree(ctx, formFields, PDF_NAME(Kids), OnSigFieldArrive, nullptr, &fields, ftName, &ftVal);
}

int EngineMupdfCountSignedSignatures(EngineBase* engine) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc) {
        return 0;
    }
    ScopedRecursiveMutex scope(&e->docLock);
    fz_context* ctx = e->BaseCtx(scope);
    Vec<pdf_obj*> fields;
    int n = 0;
    fz_var(n);
    fz_try(ctx) {
        CollectSignatureFields(ctx, e->pdfdoc, fields);
        for (pdf_obj* field : fields) {
            if (pdf_signature_is_signed(ctx, e->pdfdoc, field)) {
                n++;
            }
        }
    }
    fz_always(ctx) {
        for (pdf_obj* field : fields) {
            pdf_drop_obj(ctx, field);
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return n;
}

#if OS_WIN || OS_DARWIN || defined(SUMATRA_HAVE_OPENSSL)
// where the signature shows on its page, in the coordinates the app uses
static RectF SigFieldRect(fz_context* ctx, pdf_obj* field) {
    RectF res;
    pdf_obj* page = pdf_dict_get(ctx, field, PDF_NAME(P));
    if (!page) {
        return res;
    }
    fz_try(ctx) {
        fz_rect r = pdf_dict_get_rect(ctx, field, PDF_NAME(Rect));
        if (!fz_is_empty_rect(r)) {
            fz_matrix ctm;
            pdf_page_obj_transform(ctx, page, nullptr, &ctm);
            r = fz_transform_rect(r, ctm);
            res = RectF(r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0);
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return res;
}

static int PageNoForSigField(fz_context* ctx, pdf_document* pdfdoc, pdf_obj* field) {
    pdf_obj* page = pdf_dict_get(ctx, field, PDF_NAME(P));
    if (page) {
        int pageNo = pdf_lookup_page_number(ctx, pdfdoc, page);
        return pageNo >= 0 ? pageNo + 1 : 0;
    }
    // /P is optional (mupdf doesn't write it for a field it makes): the page
    // whose /Annots has the field, or one of its widgets
    pdf_obj* kids = pdf_dict_get(ctx, field, PDF_NAME(Kids));
    int nPages = pdf_count_pages(ctx, pdfdoc);
    for (int i = 0; i < nPages; i++) {
        pdf_obj* annots = pdf_dict_get(ctx, pdf_lookup_page_obj(ctx, pdfdoc, i), PDF_NAME(Annots));
        int n = pdf_array_len(ctx, annots);
        for (int k = 0; k < n; k++) {
            pdf_obj* a = pdf_array_get(ctx, annots, k);
            if (pdf_objcmp(ctx, a, field) == 0) {
                return i + 1;
            }
            for (int j = 0; j < pdf_array_len(ctx, kids); j++) {
                if (pdf_objcmp(ctx, a, pdf_array_get(ctx, kids, j)) == 0) {
                    return i + 1;
                }
            }
        }
    }
    return 0;
}

static void AppendSigDictText(fz_context* ctx, str::Builder& out, pdf_obj* sigDict, Str label, pdf_obj* key) {
    const char* value = nullptr;
    fz_try(ctx) {
        pdf_obj* obj = pdf_dict_get(ctx, sigDict, key);
        if (obj) {
            value = pdf_to_text_string(ctx, obj);
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        value = nullptr;
    }
    if (value && *value) {
        out.Append(fmt("  %s: %s\n", label, Str(value)));
    }
}

// a certifying signature: its DocMDP transform says what the document allows
static void AppendSigCertification(fz_context* ctx, str::Builder& out, pdf_obj* sigDict) {
    int perm = 0;
    bool locksDoc = false;
    fz_try(ctx) {
        pdf_obj* refs = pdf_dict_get(ctx, sigDict, PDF_NAME(Reference));
        int n = pdf_array_len(ctx, refs);
        for (int i = 0; i < n; i++) {
            pdf_obj* r = pdf_array_get(ctx, refs, i);
            pdf_obj* method = pdf_dict_get(ctx, r, PDF_NAME(TransformMethod));
            pdf_obj* params = pdf_dict_get(ctx, r, PDF_NAME(TransformParams));
            if (method == PDF_NAME(DocMDP)) {
                perm = pdf_dict_get_int(ctx, params, PDF_NAME(P));
            } else if (method == PDF_NAME(FieldMDP)) {
                // PDF 2.0 field lock: the last signer locked the document
                locksDoc = pdf_dict_get_int(ctx, params, PDF_NAME(P)) == 1;
            }
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        perm = 0;
    }
    if (locksDoc) {
        out.Append(StrL("  Locks the document: no changes allowed after this signature\n"));
    }
    Str allows;
    switch (perm) {
        case kPdfCertifyNoChanges:
            allows = StrL("no changes allowed");
            break;
        case kPdfCertifyFormsAndSigning:
            allows = StrL("form filling and signing allowed");
            break;
        case kPdfCertifyFormsSigningAndAnnots:
            allows = StrL("form filling, signing and annotations allowed");
            break;
        default:
            return;
    }
    out.Append(fmt("  Certified: %s\n", allows));
}

// where the bytes a signature covers end; 0 without a byte range
static i64 SigCoveredEnd(fz_context* ctx, pdf_document* doc, pdf_obj* field) {
    i64 end = 0;
    fz_try(ctx) {
        int n = pdf_signature_byte_range(ctx, doc, field, nullptr);
        if (n > 0) {
            fz_range* ranges = AllocArrayTemp<fz_range>(n);
            pdf_signature_byte_range(ctx, doc, field, ranges);
            end = ranges[n - 1].offset + (i64)ranges[n - 1].length;
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return end;
}

// signatures applied after this one. mupdf's "changed since signing" only
// compares file lengths, so a chain of signatures looks like an edit of
// every signature but the last (discussion #6315)
static int LaterSignatures(fz_context* ctx, pdf_document* doc, const Vec<pdf_obj*>& fields, pdf_obj* field) {
    i64 end = SigCoveredEnd(ctx, doc, field);
    if (end <= 0) {
        return 0;
    }
    int n = 0;
    for (pdf_obj* f : fields) {
        if (f != field && pdf_signature_is_signed(ctx, doc, f) && SigCoveredEnd(ctx, doc, f) > end) {
            n++;
        }
    }
    return n;
}

static void AppendSigValidation(str::Builder& out, pdf_signature_error certErr, pdf_signature_error digestErr,
                                bool edits, int laterSigs, int signingUpdates) {
    if (certErr != PDF_SIGNATURE_ERROR_OKAY) {
        out.Append(fmt("  Certificate: %s\n", Str(pdf_signature_error_description(certErr))));
    }
    if (digestErr != PDF_SIGNATURE_ERROR_OKAY) {
        out.Append(fmt("  Digest: %s\n", Str(pdf_signature_error_description(digestErr))));
    } else if (signingUpdates == (PDF_SIGNING_UPDATE_VALIDATION | PDF_SIGNING_UPDATE_APPROVAL)) {
        out.Append(
            StrL("  Only permitted signature validation data, document timestamps or additional signatures "
                 "were added after signing.\n"));
    } else if (signingUpdates == PDF_SIGNING_UPDATE_VALIDATION) {
        out.Append(
            StrL("  Only permitted signature validation data or document timestamps were added after signing.\n"));
    } else if (edits && laterSigs > 0) {
        out.Append(fmt("  %d later signature(s) were added; the bytes this signature covers are intact.\n", laterSigs));
    } else if (signingUpdates == PDF_SIGNING_UPDATE_APPROVAL) {
        out.Append(StrL("  Only permitted additional signatures were added after signing.\n"));
    } else if (edits) {
        out.Append(StrL("  The document was changed since the signature was applied.\n"));
    } else {
        out.Append(StrL("  The document wasn't changed since the signature was applied.\n"));
    }
}
#endif

static const char* SigSubFilter(fz_context* ctx, pdf_obj* vDict) {
    pdf_obj* sf = pdf_dict_get(ctx, vDict, PDF_NAME(SubFilter));
    if (!sf) {
        return nullptr;
    }
    return pdf_to_name(ctx, sf);
}

static bool SubFilterIsDocTimeStamp(const char* sf) {
    return sf && str::Eq(Str(sf), StrL("ETSI.RFC3161"));
}

#if OS_WIN || OS_DARWIN || defined(SUMATRA_HAVE_OPENSSL)
static int SigningUpdates(fz_context* ctx, pdf_document* doc, pdf_obj* field) {
    return pdf_classify_signing_updates(ctx, doc, SigCoveredEnd(ctx, doc, field));
}
#endif

#if OS_WIN
static const EutlLookup* gEutlLookup = nullptr;

void SetEutlLookup(const EutlLookup* lookup) {
    gEutlLookup = lookup;
}

static TempStr FormatUnixTimeTemp(int64_t unixSecs) {
    if (unixSecs <= 0) {
        return {};
    }
    time_t t = (time_t)unixSecs;
    struct tm tm;
    if (gmtime_s(&tm, &t) != 0) {
        return {};
    }
    char buf[64];
    strftime(buf, sizeof buf, "%Y/%m/%d %H:%M:%S UTC", &tm);
    return str::DupTemp(Str(buf));
}

#if IS_DEBUG
bool EngineMupdf_UnitTestFormatUnixTime() {
    // a certificate's notAfter can be past what gmtime_s handles (year 3000)
    constexpr int64_t kYear9999 = 253402300799LL;
    return str::Eq(FormatUnixTimeTemp(86400), StrL("1970/01/02 00:00:00 UTC")) &&
           len(FormatUnixTimeTemp(kYear9999)) == 0;
}
#endif

static TempStr FormatPdfDateRawTemp(fz_context* ctx, pdf_obj* obj) {
    if (!obj) {
        return {};
    }
    const char* raw = nullptr;
    fz_try(ctx) {
        raw = pdf_to_str_buf(ctx, obj);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        raw = nullptr;
    }
    if (!raw || !raw[0]) {
        return {};
    }
    Str s = Str(raw);
    str::TrimPrefix(s, StrL("D:"));
    if (s.len < 14) {
        return {};
    }
    char buf[80];
    int n =
        snprintf(buf, sizeof(buf), "%.4s/%.2s/%.2s %.2s:%.2s:%.2s", s.s, s.s + 4, s.s + 6, s.s + 8, s.s + 10, s.s + 12);
    if (n < 0) {
        return {};
    }
    if (s.len > 14) {
        Str tz = Str(s.s + 14, s.len - 14);
        if (tz.len > 0 && (tz.s[0] == '+' || tz.s[0] == '-' || tz.s[0] == 'Z')) {
            snprintf(buf + n, sizeof(buf) - (size_t)n, " %s", tz.s);
        }
    }
    return str::DupTemp(Str(buf));
}

static bool PdfHasDssRevocation(fz_context* ctx, pdf_document* pdfdoc) {
    pdf_obj* root = pdf_dict_get(ctx, pdf_trailer(ctx, pdfdoc), PDF_NAME(Root));
    pdf_obj* dss = root ? pdf_dict_gets(ctx, root, "DSS") : nullptr;
    if (!dss) {
        return false;
    }
    pdf_obj* crls = pdf_dict_gets(ctx, dss, "CRLs");
    pdf_obj* ocsps = pdf_dict_gets(ctx, dss, "OCSPs");
    int nCrl = crls ? pdf_array_len(ctx, crls) : 0;
    int nOcsp = ocsps ? pdf_array_len(ctx, ocsps) : 0;
    return nCrl > 0 || nOcsp > 0;
}

static bool SubFilterIsCades(const char* sf) {
    return sf && str::StartsWith(Str(sf), StrL("ETSI.CAdES"));
}

// what an open list says about one chain, as anchor_fn
struct EutlAnchorArgs {
    void* list = nullptr;
    i64 when = 0;
    EutlKind kind = EutlKind::CA;
};

static int EutlAnchorStatus(void* ud, const unsigned char* der, int derLen) {
    auto* args = (EutlAnchorArgs*)ud;
    if (!gEutlLookup || !args->list) {
        return 0;
    }
    return gEutlLookup->status(args->list, (const u8*)der, derLen, args->when, args->kind);
}

// what makes a signature qualified: a qualified certificate on a qualified
// device, from a CA the list says was granted that service when it was signed
enum class SigLevel {
    None,
    // claims to be qualified, but the list doesn't back it
    QualifiedClaim,
    AdvancedOnQc,
    QualifiedESig,
    QualifiedESeal,
};

static SigLevel QualifiedLevel(const pkcs7_windows_sig_info& info, const pkcs7_windows_chain_info& chain) {
    if (!info.has_qc_statement) {
        return SigLevel::None;
    }
    if (!info.qc_compliance || !chain.eu_chain_ok) {
        return SigLevel::QualifiedClaim;
    }
    bool isSeal = info.qc_type == PKCS7_QC_TYPE_ESEAL;
    int need = isSeal ? kEutlESeal : kEutlESig;
    if (info.qc_type == PKCS7_QC_TYPE_WEB || (chain.eu_status & need) == 0) {
        return SigLevel::QualifiedClaim;
    }
    if (!info.qc_sscd) {
        return SigLevel::AdvancedOnQc;
    }
    return isSeal ? SigLevel::QualifiedESeal : SigLevel::QualifiedESig;
}

static void AppendTrustSource(str::Builder& s, const pkcs7_windows_chain_info& chain) {
    if (chain.eu_chain_ok && chain.eu_status != 0) {
        s.Append(StrL("  Source of trust: European Union Trusted List (EUTL)\n"));
    } else if (chain.os_trusted) {
        s.Append(StrL("  Source of trust: Windows Certificate Store\n"));
    } else {
        s.Append(StrL("  Source of trust: none\n"));
    }
}

// a timestamp only proves a time if its own signer is trusted at that time
static bool TimestampIsTrusted(fz_context* ctx, unsigned char* tok, size_t tokLen, i64 genTime, void* eutlList) {
    if (genTime <= 0) {
        return false;
    }
    EutlAnchorArgs anchor;
    anchor.list = eutlList;
    anchor.when = genTime;
    anchor.kind = EutlKind::TSA;
    void* store = (gEutlLookup && eutlList) ? gEutlLookup->store(eutlList) : nullptr;
    pkcs7_windows_chain_info chain{};
    pkcs7_windows_check_chain(ctx, tok, tokLen, genTime, store, nullptr, EutlAnchorStatus, &anchor, &chain);
    return chain.os_trusted || chain.eu_chain_ok;
}

// where in the file what the signature covers ends
static i64 SigCoveredEnd(fz_context* ctx, pdf_obj* vDict) {
    pdf_obj* range = pdf_dict_get(ctx, vDict, PDF_NAME(ByteRange));
    int n = range ? pdf_array_len(ctx, range) : 0;
    if (n < 2) {
        return 0;
    }
    return pdf_to_int64(ctx, pdf_array_get(ctx, range, n - 2)) + pdf_to_int64(ctx, pdf_array_get(ctx, range, n - 1));
}

// A trusted document timestamp also proves when the signatures it covers
// existed (PAdES B-LTA). Returns 0 if none does.
static i64 DocTimestampCovering(fz_context* ctx, pdf_document* pdfdoc, const Vec<pdf_obj*>& fields, pdf_obj* sigV,
                                void* eutlList) {
    i64 sigEnd = SigCoveredEnd(ctx, sigV);
    i64 earliest = 0;
    for (pdf_obj* field : fields) {
        pdf_obj* v = pdf_dict_get(ctx, field, PDF_NAME(V));
        if (!v || v == sigV || !SubFilterIsDocTimeStamp(SigSubFilter(ctx, v)) || SigCoveredEnd(ctx, v) <= sigEnd) {
            continue;
        }
        char* contents = nullptr;
        fz_stream* stm = nullptr;
        fz_buffer* stamped = nullptr;
        fz_var(contents);
        fz_var(stm);
        fz_var(stamped);
        fz_try(ctx) {
            size_t n = pdf_signature_contents(ctx, pdfdoc, field, &contents);
            stm = pdf_signature_hash_bytes(ctx, pdfdoc, field);
            stamped = fz_read_all(ctx, stm, 64 * 1024);
            i64 genTime = 0;
            bool ok = n > 0 &&
                      pkcs7_windows_verify_ts(ctx, (unsigned char*)contents, n, stamped->data, stamped->len, &genTime);
            if (ok && TimestampIsTrusted(ctx, (unsigned char*)contents, n, genTime, eutlList) &&
                (earliest == 0 || genTime < earliest)) {
                earliest = genTime;
            }
        }
        fz_always(ctx) {
            fz_drop_buffer(ctx, stamped);
            fz_drop_stream(ctx, stm);
            fz_free(ctx, contents);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
        }
    }
    return earliest;
}

static void AppendQualifiedLine(str::Builder& s, SigLevel level, Str listDate) {
    switch (level) {
        case SigLevel::None:
            break;
        case SigLevel::QualifiedClaim:
            if (len(listDate) == 0) {
                s.Append(StrL("  The certificate says it is qualified, but the EU Trusted List isn't downloaded.\n"));
            } else {
                s.Append(
                    fmt("  The certificate says it is qualified, but the EU Trusted List (last checked on %s) "
                        "doesn't confirm it.\n",
                        listDate));
            }
            break;
        case SigLevel::AdvancedOnQc:
            s.Append(
                fmt("  This is an advanced electronic signature with a qualified certificate, based on EU "
                    "Trusted List information last checked on %s.\n",
                    listDate));
            break;
        case SigLevel::QualifiedESig:
            s.Append(
                fmt("  This is a Qualified Electronic Signature according to EU Regulation 910/2014, based on "
                    "EU Trusted List information last checked on %s.\n",
                    listDate));
            break;
        case SigLevel::QualifiedESeal:
            s.Append(
                fmt("  This is a Qualified Electronic Seal according to EU Regulation 910/2014, based on EU "
                    "Trusted List information last checked on %s.\n",
                    listDate));
            break;
    }
}

static void AppendRevocationLine(str::Builder& s, const pkcs7_windows_chain_info& chain) {
    switch (chain.revocation) {
        case PKCS7_REV_REVOKED:
            s.Append(StrL("  Revocation: the certificate was revoked.\n"));
            break;
        case PKCS7_REV_GOOD:
            if (chain.revoked_later) {
                s.Append(StrL("  Revocation: the certificate was revoked, but only after this signature was made.\n"));
            } else {
                s.Append(StrL("  Revocation: the certificate wasn't revoked.\n"));
            }
            break;
        case PKCS7_REV_UNKNOWN:
            s.Append(StrL("  Revocation: not checked, no revocation data is available.\n"));
            break;
    }
}

// the CRLs and OCSP responses in the document's security store
static pkcs7_windows_rev_data* LoadDssRevocation(fz_context* ctx, pdf_document* pdfdoc) {
    pdf_obj* root = pdf_dict_get(ctx, pdf_trailer(ctx, pdfdoc), PDF_NAME(Root));
    pdf_obj* dss = root ? pdf_dict_gets(ctx, root, "DSS") : nullptr;
    if (!dss) {
        return nullptr;
    }
    pkcs7_windows_rev_data* rev = pkcs7_windows_rev_new();
    for (int isOcsp = 0; rev && isOcsp < 2; isOcsp++) {
        pdf_obj* arr = pdf_dict_gets(ctx, dss, isOcsp ? "OCSPs" : "CRLs");
        int n = arr ? pdf_array_len(ctx, arr) : 0;
        for (int i = 0; i < n; i++) {
            fz_buffer* buf = nullptr;
            fz_var(buf);
            fz_try(ctx) {
                buf = pdf_load_stream(ctx, pdf_array_get(ctx, arr, i));
                if (isOcsp) {
                    pkcs7_windows_rev_add_ocsp(ctx, rev, buf->data, buf->len);
                } else {
                    pkcs7_windows_rev_add_crl(rev, buf->data, buf->len);
                }
            }
            fz_always(ctx) {
                fz_drop_buffer(ctx, buf);
            }
            fz_catch(ctx) {
                fz_report_error(ctx);
            }
        }
    }
    return rev;
}

static void AppendVerdict(str::Builder& s, PdfSigSummary* sum, PdfSigEntry* entry, bool isDocTs, SigLevel level,
                          const pkcs7_windows_chain_info& chain, pdf_signature_error digErr, bool unexpectedEdit,
                          i64 provenTime) {
    bool trusted = chain.os_trusted || chain.eu_chain_ok;
    Str status;
    bool invalid = false;
    bool unknown = false;
    bool qualified = false;
    if (isDocTs) {
        if (provenTime > 0 && trusted) {
            status = TrN("Valid document timestamp.");
        } else {
            status = TrN("Validity unknown: the document timestamp couldn't be verified.");
            unknown = true;
        }
    } else if (digErr != PDF_SIGNATURE_ERROR_OKAY) {
        status = TrN("Invalid: the signed part of the document doesn't match the signature.");
        invalid = true;
    } else if (chain.revocation == PKCS7_REV_REVOKED) {
        status = TrN("Invalid: the signer's certificate was revoked.");
        invalid = true;
    } else if (!trusted) {
        status = TrN("Validity unknown: the signer's identity couldn't be verified.");
        unknown = true;
    } else if (unexpectedEdit) {
        status = TrN("Validity unknown: the document was changed after this signature.");
        unknown = true;
    } else if (level == SigLevel::QualifiedESig) {
        status = TrN("Valid qualified electronic signature.");
        qualified = true;
    } else if (level == SigLevel::QualifiedESeal) {
        status = TrN("Valid qualified electronic seal.");
        qualified = true;
    } else {
        status = TrN("Valid signature.");
    }
    s.Append(fmt("  Status: %s\n", status));
    if (entry) {
        entry->status = str::Dup(status);
        entry->verdict = invalid     ? SigVerdict::Invalid
                         : unknown   ? SigVerdict::Unknown
                         : qualified ? SigVerdict::ValidQualified
                                     : SigVerdict::Valid;
    }
    if (sum) {
        sum->anyInvalid |= invalid;
        sum->anyUnknown |= unknown;
        sum->nSigned += isDocTs ? 0 : 1;
        sum->nQualified += qualified ? 1 : 0;
    }
}

static pdf_signature_error CertErrFromChain(const pkcs7_windows_chain_info& chain) {
    if (chain.no_certificate) {
        return PDF_SIGNATURE_ERROR_NO_CERTIFICATE;
    }
    if (chain.os_trusted || chain.eu_chain_ok) {
        return PDF_SIGNATURE_ERROR_OKAY;
    }
    if (chain.self_signed) {
        return PDF_SIGNATURE_ERROR_SELF_SIGNED;
    }
    if (chain.untrusted_root) {
        return PDF_SIGNATURE_ERROR_SELF_SIGNED_IN_CHAIN;
    }
    return PDF_SIGNATURE_ERROR_NOT_TRUSTED;
}

static void AppendLtvLine(str::Builder& s, bool ltv, int64_t notAfterUnix) {
    if (ltv) {
        s.Append(StrL("  This signature is LTV enabled.\n"));
        return;
    }
    TempStr exp = FormatUnixTimeTemp(notAfterUnix);
    if (exp) {
        s.Append(fmt("  This signature isn't LTV enabled and expires after: %s\n", exp));
    } else {
        s.Append(StrL("  This signature isn't LTV enabled.\n"));
    }
}

static void AppendPadesLevel(str::Builder& s, bool isCades, bool hasTs, bool ltv, bool hasDocTs, bool isDocTs,
                             bool hasPolicy) {
    if (isDocTs) {
        return;
    }
    if (!isCades) {
        return;
    }
    const char* level = "PAdES B-B";
    if (hasDocTs && ltv && hasTs) {
        level = "PAdES B-LTA";
    } else if (ltv && hasTs) {
        level = "PAdES B-LT";
    } else if (hasTs) {
        level = "PAdES B-T";
    }
    if (hasPolicy && str::Eq(Str(level), StrL("PAdES B-B"))) {
        s.Append(StrL("  Signature level: PAdES-EPES\n"));
        return;
    }
    s.Append(fmt("  Signature level: %s\n", Str(level)));
}

static void AppendSignatureFieldInfo(fz_context* ctx, str::Builder& s, pdf_pkcs7_verifier* verifier,
                                     pdf_document* pdfdoc, pdf_obj* sigObj, int sigNo, int pageNo, bool docHasDss,
                                     bool docHasDocTs, int laterSigs, void* eutlList, const Vec<pdf_obj*>& fields,
                                     pkcs7_windows_rev_data* docRev, PdfSigResult* res) {
    if (len(s) > 0) {
        s.AppendChar('\n');
    }
    int sectionStart = len(s);
    pdf_obj* vDict = pdf_dict_get(ctx, sigObj, PDF_NAME(V));
    if (!vDict) {
        vDict = sigObj;
    }
    const char* subFilter = SigSubFilter(ctx, vDict);
    bool isDocTs = SubFilterIsDocTimeStamp(subFilter);
    bool isSigned = pdf_signature_is_signed(ctx, pdfdoc, sigObj);
    if (!isSigned && isDocTs && pdf_dict_get(ctx, vDict, PDF_NAME(Contents))) {
        isSigned = true;
    }
    if (isDocTs) {
        s.Append(fmt("Signature %d (document timestamp):\n", sigNo));
    } else if (pageNo > 0) {
        s.Append(fmt("Signature %d (page %d):\n", sigNo, pageNo));
    } else {
        s.Append(fmt("Signature %d:\n", sigNo));
    }
    if (!isSigned) {
        s.Append(StrL("  not signed\n"));
        return;
    }

    char* contents = nullptr;
    size_t contentsLen = 0;
    pkcs7_windows_sig_info info{};
    pkcs7_windows_chain_info chain{};
    EutlAnchorArgs anchor;
    anchor.list = eutlList;
    anchor.when = time(nullptr);
    anchor.kind = isDocTs ? EutlKind::TSA : EutlKind::CA;
    void* eutlStore = (gEutlLookup && eutlList) ? gEutlLookup->store(eutlList) : nullptr;
    // the time this signature is checked as of: a trusted timestamp proves
    // when it was made, without one all we have is now
    i64 provenTime = 0;
    fz_var(contents);
    fz_var(contentsLen);
    fz_var(provenTime);
    fz_try(ctx) {
        contentsLen = pdf_signature_contents(ctx, pdfdoc, sigObj, &contents);
        if (contentsLen > 0) {
            pkcs7_windows_inspect(ctx, (unsigned char*)contents, contentsLen, &info);
            for (int ti = 0; ti < info.n_ts; ti++) {
                pkcs7_windows_ts_info& ts = info.ts[ti];
                if (ts.verified && TimestampIsTrusted(ctx, ts.token, ts.token_len, ts.gen_time_unix, eutlList)) {
                    if (provenTime == 0 || ts.gen_time_unix < provenTime) {
                        provenTime = ts.gen_time_unix;
                    }
                } else {
                    ts.verified = 0;
                }
            }
            if (provenTime == 0 && !isDocTs) {
                provenTime = DocTimestampCovering(ctx, pdfdoc, fields, vDict, eutlList);
            }
            if (isDocTs) {
                // a document timestamp's own time, once checked
                fz_stream* stm = pdf_signature_hash_bytes(ctx, pdfdoc, sigObj);
                fz_buffer* stamped = nullptr;
                fz_var(stamped);
                fz_try(ctx) {
                    stamped = fz_read_all(ctx, stm, 64 * 1024);
                    i64 genTime = 0;
                    if (pkcs7_windows_verify_ts(ctx, (unsigned char*)contents, contentsLen, stamped->data, stamped->len,
                                                &genTime)) {
                        provenTime = genTime;
                    }
                }
                fz_always(ctx) {
                    fz_drop_buffer(ctx, stamped);
                    fz_drop_stream(ctx, stm);
                }
                fz_catch(ctx) {
                    fz_rethrow(ctx);
                }
            }
            if (provenTime > 0) {
                anchor.when = provenTime;
            }
            pkcs7_windows_check_chain(ctx, (unsigned char*)contents, contentsLen, provenTime, eutlStore, docRev,
                                      EutlAnchorStatus, &anchor, &chain);
        }
    }
    fz_always(ctx) {
        fz_free(ctx, contents);
        contents = nullptr;
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }

    pdf_signature_error digErr = PDF_SIGNATURE_ERROR_UNKNOWN;
    bool edits = false;
    fz_try(ctx) {
        digErr = pdf_check_digest(ctx, verifier, pdfdoc, sigObj);
        edits = pdf_signature_incremental_change_since_signing(ctx, pdfdoc, sigObj);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    int signingUpdates = edits && digErr == PDF_SIGNATURE_ERROR_OKAY ? SigningUpdates(ctx, pdfdoc, sigObj) : 0;
    // A timestamp's presence cannot account for changes to ordinary PDF data.
    if (docHasDocTs && !signingUpdates) {
        laterSigs = 0;
    }
    SigLevel level = QualifiedLevel(info, chain);
    PdfSigEntry* entry = res ? new PdfSigEntry() : nullptr;
    bool unexpectedEdit = edits && !signingUpdates && laterSigs == 0;
    AppendVerdict(s, res ? &res->sum : nullptr, entry, isDocTs, level, chain, digErr, unexpectedEdit, provenTime);

    s.Append(isDocTs ? StrL("  Timestamp certificate:\n") : StrL("  User certificate:\n"));
    AppendTrustSource(s, chain);
    if (info.signer_cn && info.signer_cn[0]) {
        s.Append(fmt("  Signed by: %s\n", Str(info.signer_cn)));
    } else {
        s.Append(StrL("  Signed by: (unknown)\n"));
    }

    // a document timestamp's /M isn't proof of anything: ETSI EN 319 142-1 5.4.3
    // says to ignore it and use the token's time
    TempStr signedAt;
    if (isDocTs && provenTime > 0) {
        signedAt = FormatUnixTimeTemp(provenTime);
    } else if (!isDocTs) {
        signedAt = FormatPdfDateRawTemp(ctx, pdf_dict_get(ctx, vDict, PDF_NAME(M)));
    }
    if (len(signedAt) == 0 && info.gen_time_unix > 0) {
        signedAt = FormatUnixTimeTemp(info.gen_time_unix);
    }
    if (len(signedAt) == 0 && info.n_ts > 0) {
        signedAt = FormatUnixTimeTemp(info.ts[0].gen_time_unix);
    }
    if (signedAt) {
        s.Append(fmt("  Signature time: %s\n", signedAt));
        if (isDocTs && provenTime > 0) {
            s.Append(StrL("  The time and date displayed is from the secure time & date server.\n"));
        } else if (isDocTs) {
            s.Append(StrL("  This timestamp couldn't be verified.\n"));
        } else {
            s.Append(StrL("  The time and date displayed is from the user device.\n"));
        }
    }
    if (info.issuer_cn && info.issuer_cn[0]) {
        s.Append(fmt("  Certificate issued by: %s\n", Str(info.issuer_cn)));
    }
    int validityStart = len(s);
    if (!isDocTs) {
        Str listDate = (gEutlLookup && eutlList) ? gEutlLookup->date(eutlList) : Str();
        AppendQualifiedLine(s, level, listDate);
    }

    if (!isDocTs) {
        if (provenTime > 0) {
            s.Append(StrL("  The signature was validated as of the secure (timestamp) time.\n"));
        } else {
            s.Append(StrL("  The signature was validated as of the current time.\n"));
        }
        if (chain.not_time_valid) {
            s.Append(
                StrL("  The certificate isn't valid at that time, and no trusted timestamp proves the "
                     "signature was made while it was.\n"));
        }
    }

    pdf_signature_error certErr = CertErrFromChain(chain);
    if (!isDocTs) {
        AppendSigValidation(s, certErr, digErr, edits, laterSigs, signingUpdates);
    }

    AppendRevocationLine(s, chain);
    bool ltv = docHasDss;
    // long-term validation needs the document to carry the proof itself
    AppendLtvLine(s, chain.revocation_embedded && chain.revocation == PKCS7_REV_GOOD, info.not_after_unix);
    int validityEnd = len(s);
    if (info.hash_algo) {
        s.Append(fmt("  Hash algorithm: %s\n", Str(info.hash_algo)));
    }
    if (info.sig_algo) {
        s.Append(fmt("  Signature algorithm: %s\n", Str(info.sig_algo)));
    }
    if (info.digest_hex) {
        s.Append(fmt("  Document hash: %s\n", Str(info.digest_hex)));
    }
    if (info.policy_oid) {
        s.Append(fmt("  Policy ID: %s\n", Str(info.policy_oid)));
    }
    bool isCades = SubFilterIsCades(subFilter) || info.has_cades_attr;
    AppendPadesLevel(s, isCades, info.has_timestamp, ltv, docHasDocTs, isDocTs, info.has_sig_policy_attr);

    // ignored for document timestamps (ETSI EN 319 142-1 5.4.3)
    if (!isDocTs) {
        AppendSigDictText(ctx, s, vDict, StrL("reason"), PDF_NAME(Reason));
        AppendSigDictText(ctx, s, vDict, StrL("location"), PDF_NAME(Location));
        AppendSigDictText(ctx, s, vDict, StrL("contact"), PDF_NAME(ContactInfo));
    }
    AppendSigCertification(ctx, s, vDict);

    for (int ti = 0; ti < info.n_ts; ti++) {
        const pkcs7_windows_ts_info& ts = info.ts[ti];
        s.Append(StrL("  -----\n"));
        s.Append(StrL("  Included Time Stamp:\n"));
        if (ts.signer_cn && ts.signer_cn[0]) {
            s.Append(fmt("  Signed by: %s\n", Str(ts.signer_cn)));
        }
        TempStr tsTime = FormatUnixTimeTemp(ts.gen_time_unix);
        if (tsTime) {
            s.Append(fmt("  Signature time: %s\n", tsTime));
            if (ts.verified) {
                s.Append(StrL("  The time and date displayed is from the secure time & date server.\n"));
            } else {
                s.Append(StrL("  This timestamp couldn't be verified, so this time proves nothing.\n"));
            }
        }
        if (ts.issuer_cn && ts.issuer_cn[0]) {
            s.Append(fmt("  Certificate issued by: %s\n", Str(ts.issuer_cn)));
        }
        AppendLtvLine(s, ltv, ts.not_after_unix);
        if (ts.hash_algo) {
            s.Append(fmt("  Hash algorithm: %s\n", Str(ts.hash_algo)));
        }
        if (ts.policy_oid) {
            s.Append(fmt("  Policy ID: %s\n", Str(ts.policy_oid)));
        }
    }

    if (entry) {
        Str all = ToStr(s);
        entry->isDocTimestamp = isDocTs;
        entry->pageNo = pageNo;
        entry->signer = str::Dup(Str(info.signer_cn));
        entry->validity = str::Dup(Str(all.s + validityStart, validityEnd - validityStart));
        entry->details = str::Dup(Str(all.s + sectionStart, len(all) - sectionStart));
        entry->certDer = str::Dup(Str((const char*)info.cert_der, info.cert_der_len));
        entry->rect = SigFieldRect(ctx, sigObj);
        VecAppend(res->entries, entry);
    }
    pkcs7_windows_sig_info_free(ctx, &info);
}

PdfSigCert::~PdfSigCert() {
    str::Free(label);
    str::Free(der);
}

static TempStr GetSignatures(EngineMupdf* e, PdfSigResult* res);

PdfSigEntry::~PdfSigEntry() {
    str::Free(signer);
    str::Free(status);
    str::Free(validity);
    str::Free(details);
    str::Free(certDer);
}

PdfSigResult::~PdfSigResult() {
    DeleteVecMembers(entries);
}

// Certificates OFD signer certificates can chain to: roots are trusted, intermediates only
// connect a signer to a root. Both as DER.
struct OfdTrust {
    StrVec roots;
    StrVec intermediates;
};

static void AppendStoreCerts(const WCHAR* storeName, StrVec& out) {
    HCERTSTORE store = CertOpenSystemStoreW(0, storeName);
    if (!store) {
        return;
    }
    for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(store, nullptr); c; c = CertEnumCertificatesInStore(store, c)) {
        out.Append(Str((const char*)c->pbCertEncoded, (int)c->cbCertEncoded));
    }
    CertCloseStore(store, 0);
}

// a certificate file, DER or PEM ("-----BEGIN CERTIFICATE-----")
static void AppendCertFile(Str path, StrVec& out) {
    Str data = file::ReadFile(path);
    if (len(data) == 0) {
        logf("OfdTrustedCertificates: can't read '%s'\n", path);
        return;
    }
    if (!str::Contains(data, StrL("-----BEGIN"))) {
        out.Append(data);
        str::Free(data);
        return;
    }
    DWORD n = 0;
    if (CryptStringToBinaryA(data.s, (DWORD)data.len, CRYPT_STRING_BASE64HEADER, nullptr, &n, nullptr, nullptr)) {
        Str der = AllocStrTemp((int)n);
        if (CryptStringToBinaryA(data.s, (DWORD)data.len, CRYPT_STRING_BASE64HEADER, (BYTE*)der.s, &n, nullptr,
                                 nullptr)) {
            out.Append(Str(der.s, (int)n));
        }
    }
    str::Free(data);
}

static void LoadOfdTrust(const Vec<Str>* trustedFiles, OfdTrust& trust) {
    AppendStoreCerts(L"ROOT", trust.roots);
    AppendStoreCerts(L"CA", trust.intermediates);
    if (!trustedFiles) {
        return;
    }
    for (Str path : *trustedFiles) {
        AppendCertFile(path, trust.roots);
    }
}

static TempStr CertSubjectTemp(Str der) {
    PCCERT_CONTEXT c = CertCreateCertificateContext(X509_ASN_ENCODING, (const BYTE*)der.s, (DWORD)der.len);
    if (!c) {
        return {};
    }
    WCHAR name[256]{};
    CertGetNameStringW(c, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, dimof(name));
    CertFreeCertificateContext(c);
    return ToUtf8Temp(WStr(name));
}

// The trusted root the certificate chains to, empty if none. SM2 certificates are
// checked here: Windows' own chain building doesn't know SM2.
static TempStr OfdTrustedRootTemp(fz_context* ctx, Str cert, OfdTrust& trust) {
    constexpr int kMaxChain = 8;
    auto issuedBy = [ctx](Str c, Str issuer) {
        return ofd_cert_issued_by(ctx, (const u8*)c.s, (size_t)c.len, (const u8*)issuer.s, (size_t)issuer.len) != 0;
    };
    Str cur = cert;
    for (int depth = 0; depth < kMaxChain && len(cur) > 0; depth++) {
        for (Str root : trust.roots) {
            if (str::Eq(root, cur) || issuedBy(cur, root)) {
                return CertSubjectTemp(root);
            }
        }
        Str next;
        for (Str ca : trust.intermediates) {
            if (!str::Eq(ca, cur) && issuedBy(cur, ca)) {
                next = ca;
                break;
            }
        }
        cur = next;
    }
    return {};
}

// One OFD signature, or the package's integrity protection, as the signature bar, sidebar
// and dialog show it. A signature is valid when it's intact and its certificate chains to a
// trusted root.
static PdfSigEntry* OfdSigEntry(fz_context* ctx, const ofd_signature_info* info, int sigNo, OfdTrust& trust,
                                PdfSigSummary* sum) {
    const ofd_sig_check& c = info->check;
    bool integrity = info->kind == OFD_SIG_INTEGRITY;
    bool filesChanged = info->bad_file[0] != 0;
    bool filesAdded = info->files_extra > 0;
    bool filesUnchecked = !integrity && !filesChanged && info->files_ok < info->files_total;
    bool hashChanged = c.data == OFD_CHECK_FAILED;
    bool badSignature = c.signature == OFD_CHECK_FAILED;
    bool invalid = filesChanged || filesAdded || hashChanged || badSignature;
    bool intact = !invalid && !filesUnchecked && c.signature == OFD_CHECK_OK;
    // same "YYYY-MM-DD hh:mm:ss UTC" format, so they compare as strings
    bool timeKnown = c.time[0] && c.not_before[0] && c.not_after[0];
    bool certExpired = timeKnown && (strcmp(c.time, c.not_before) < 0 || strcmp(c.time, c.not_after) > 0);
    TempStr root;
    if (intact && c.cert) {
        root = OfdTrustedRootTemp(ctx, Str((const char*)c.cert->data, (int)c.cert->len), trust);
    }
    bool valid = intact && len(root) > 0 && !certExpired;

    Str status;
    if (integrity && filesAdded) {
        status = TrN("Invalid: files were added to the package after it was protected.");
    } else if (integrity && filesChanged) {
        status = TrN("Invalid: files were removed from the package after it was protected.");
    } else if (filesChanged || hashChanged) {
        status = TrN("Invalid: the signed part of the document doesn't match the signature.");
    } else if (badSignature) {
        status = TrN("Invalid: the signature doesn't match the signer's certificate.");
    } else if (!intact) {
        status = TrN("Validity unknown: the signature couldn't be checked.");
    } else if (!valid) {
        status = TrN("Validity unknown: the signer's identity couldn't be verified.");
    } else {
        status = TrN("Valid signature.");
    }

    str::Builder validity;
    if (integrity && filesChanged) {
        validity.Append(fmt("  %s is missing.\n", Str(info->bad_file)));
    } else if (filesChanged) {
        validity.Append(fmt("  %s was changed or removed after signing.\n", Str(info->bad_file)));
    }
    if (filesAdded) {
        validity.Append(
            fmt("  %d files aren't covered by the protection, e.g. %s.\n", info->files_extra, Str(info->extra_file)));
    }
    if (c.problem && !filesChanged) {
        validity.Append(fmt("  The signature couldn't be checked: %s.\n", Str(c.problem)));
    } else if (filesUnchecked) {
        validity.Append(StrL("  The signed files couldn't be checked: their digest algorithm isn't supported.\n"));
    }
    if (certExpired) {
        validity.Append(StrL("  The signer's certificate wasn't valid at the signature time.\n"));
    }
    if (intact && integrity) {
        validity.Append(fmt("  The package has the files it had when it was protected (%d files).\n", info->files_ok));
    } else if (intact) {
        validity.Append(fmt("  The document wasn't changed after it was signed (%d files checked).\n", info->files_ok));
    }
    if (intact && len(root) > 0) {
        validity.Append(fmt("  The signer's certificate chains to the trusted root %s.\n", root));
    } else if (intact) {
        validity.Append(StrL("  The signer's certificate doesn't chain to a trusted root.\n"));
    }

    str::Builder d;
    if (integrity) {
        d.Append(StrL("Integrity protection:\n"));
    } else if (info->page >= 0) {
        d.Append(fmt("Signature %d (page %d):\n", sigNo, info->page + 1));
    } else {
        d.Append(fmt("Signature %d:\n", sigNo));
    }
    if (c.signer[0]) {
        d.Append(fmt("  Signed by: %s\n", Str(c.signer)));
    }
    if (c.seal_name[0]) {
        d.Append(fmt("  Seal: %s\n", Str(c.seal_name)));
    }
    if (c.time[0]) {
        d.Append(fmt("  Signature time: %s\n", Str(c.time)));
    }
    d.Append(fmt("  Status: %s\n", status));
    d.Append(ToStr(validity));
    if (c.format) {
        d.Append(fmt("  Format: %s\n", Str(c.format)));
    }
    if (c.issuer[0]) {
        d.Append(fmt("  Certificate issued by: %s\n", Str(c.issuer)));
    }
    if (c.not_before[0] && c.not_after[0]) {
        d.Append(fmt("  Certificate valid from %s to %s\n", Str(c.not_before), Str(c.not_after)));
    }

    auto* entry = new PdfSigEntry();
    entry->verdict = invalid ? SigVerdict::Invalid : valid ? SigVerdict::Valid : SigVerdict::Unknown;
    entry->pageNo = info->page + 1;
    entry->rect = RectF(info->rect.x0, info->rect.y0, info->rect.x1 - info->rect.x0, info->rect.y1 - info->rect.y0);
    entry->signer = str::Dup(Str(c.signer[0] ? c.signer : c.seal_name));
    entry->status = str::Dup(status);
    entry->validity = str::Dup(ToStr(validity));
    entry->details = str::Dup(ToStr(d));
    if (c.cert) {
        entry->certDer = str::Dup(Str((const char*)c.cert->data, (int)c.cert->len));
    }
    sum->nSigned++;
    sum->anyInvalid |= invalid;
    sum->anyUnknown |= !invalid && !valid;
    return entry;
}

static void GetOfdSignatures(EngineMupdf* e, PdfSigResult* res, const Vec<Str>* trustedCerts) {
    fz_context* ctx = e->Ctx();
    ofd_signature_info* infos = nullptr;
    fz_try(ctx) {
        infos = ofd_check_signatures(ctx, e->_doc);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    if (!infos) {
        return;
    }
    OfdTrust trust;
    LoadOfdTrust(trustedCerts, trust);
    int sigNo = 0;
    for (ofd_signature_info* info = infos; info; info = info->next) {
        if (info->kind == OFD_SIG_SIGNATURE) {
            ++sigNo;
        }
        VecAppend(res->entries, OfdSigEntry(ctx, info, sigNo, trust, &res->sum));
    }
    ofd_drop_signature_infos(ctx, infos);
}

// Every signature's verdict, for showing them without opening Properties.
// trustedCerts: certificate files trusted as roots for OFD signatures
PdfSigResult* EngineMupdfCheckSignatures(EngineBase* engine, const Vec<Str>* trustedCerts) {
    auto* res = new PdfSigResult();
    EngineMupdf* e = AsEngineMupdf(engine);
    if (e && e->pdfdoc) {
        ScopedRecursiveMutex scope(&e->docLock);
        GetSignatures(e, res);
    } else if (e && e->_doc) {
        ScopedRecursiveMutex scope(&e->docLock);
        GetOfdSignatures(e, res, trustedCerts);
    }
    return res;
}

// Asks the CAs about this document's signers: slow, and leaves the answers in
// Windows' cache, where the next look at the signatures finds them.
void EngineMupdfFetchRevocation(EngineBase* engine) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc) {
        return;
    }
    fz_context* ctx = e->Ctx();
    StrVec blobs;
    {
        ScopedRecursiveMutex scope(&e->docLock);
        Vec<pdf_obj*> fields;
        fz_try(ctx) {
            CollectSignatureFields(ctx, e->pdfdoc, fields);
            for (pdf_obj* field : fields) {
                char* contents = nullptr;
                size_t n = pdf_signature_contents(ctx, e->pdfdoc, field, &contents);
                if (n > 0) {
                    blobs.Append(Str(contents, (int)n));
                }
                fz_free(ctx, contents);
            }
        }
        fz_always(ctx) {
            for (pdf_obj* field : fields) {
                pdf_drop_obj(ctx, field);
            }
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
        }
    }
    void* list = gEutlLookup ? gEutlLookup->open() : nullptr;
    void* store = (gEutlLookup && list) ? gEutlLookup->store(list) : nullptr;
    for (Str blob : blobs) {
        pkcs7_windows_fetch_revocation((unsigned char*)blob.s, (size_t)len(blob), 0, store);
    }
    if (gEutlLookup && list) {
        gEutlLookup->close(list);
    }
}

PdfSigCert* EngineMupdfGetSignatureCerts(EngineBase* engine) {
    PdfSigCert* head = nullptr;
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc) {
        return nullptr;
    }
    fz_context* ctx = e->Ctx();
    ScopedRecursiveMutex scope(&e->docLock);
    Vec<pdf_obj*> fields;
    fz_try(ctx) {
        CollectSignatureFields(ctx, e->pdfdoc, fields);
        int sigNo = 0;
        for (pdf_obj* field : fields) {
            ++sigNo;
            char* contents = nullptr;
            size_t contentsLen = pdf_signature_contents(ctx, e->pdfdoc, field, &contents);
            if (contentsLen == 0) {
                fz_free(ctx, contents);
                continue;
            }
            pkcs7_windows_sig_info info{};
            if (contentsLen > 0) {
                pkcs7_windows_inspect(ctx, (unsigned char*)contents, contentsLen, &info);
            }
            fz_free(ctx, contents);
            auto add = [&](const char* who, const u8* der, int derLen) {
                if (!der || derLen <= 0) {
                    return;
                }
                auto* c = new PdfSigCert;
                c->label = str::Dup(fmt("Signature %d %s", sigNo, Str(who)));
                c->der = str::Dup(Str((const char*)der, derLen));
                ListInsertEnd(&head, c);
            };
            pdf_obj* v = pdf_dict_get(ctx, field, PDF_NAME(V));
            bool docTs = SubFilterIsDocTimeStamp(SigSubFilter(ctx, v ? v : field));
            add(docTs ? "timestamp" : "signer", info.cert_der, info.cert_der_len);
            for (int ti = 0; ti < info.n_ts; ti++) {
                add("timestamp", info.ts[ti].cert_der, info.ts[ti].cert_der_len);
            }
            pkcs7_windows_sig_info_free(ctx, &info);
        }
    }
    fz_always(ctx) {
        for (pdf_obj* field : fields) {
            pdf_drop_obj(ctx, field);
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return head;
}

void FreePdfSigCerts(PdfSigCert* certs) {
    ListDelete(certs);
}
#endif

#if OS_DARWIN || defined(SUMATRA_HAVE_OPENSSL)
static void AppendOpenSslSigText(fz_context* ctx, str::Builder& out, pdf_pkcs7_verifier* verifier, pdf_document* pdfdoc,
                                 pdf_obj* field, int sigNo, int laterSigs) {
    if (len(out) > 0) {
        out.AppendChar('\n');
    }
    int pageNo = PageNoForSigField(ctx, pdfdoc, field);
    if (pageNo > 0) {
        out.Append(fmt("Signature %d (page %d):\n", sigNo, pageNo));
    } else {
        out.Append(fmt("Signature %d:\n", sigNo));
    }
    if (!pdf_signature_is_signed(ctx, pdfdoc, field)) {
        out.Append(StrL("  not signed\n"));
        return;
    }

    pdf_pkcs7_distinguished_name* name = pdf_signature_get_signatory(ctx, verifier, pdfdoc, field);
    if (name) {
        char* formatted = pdf_signature_format_distinguished_name(ctx, name);
        if (formatted && *formatted) {
            out.Append(fmt("  Signed by: %s\n", Str(formatted)));
        }
        fz_free(ctx, formatted);
        pdf_signature_drop_distinguished_name(ctx, name);
    }

    pdf_signature_error certErr = pdf_check_certificate(ctx, verifier, pdfdoc, field);
    pdf_signature_error digestErr = pdf_check_digest(ctx, verifier, pdfdoc, field);
    bool edits = pdf_signature_incremental_change_since_signing(ctx, pdfdoc, field);
    int signingUpdates = edits && digestErr == PDF_SIGNATURE_ERROR_OKAY ? SigningUpdates(ctx, pdfdoc, field) : 0;
    AppendSigValidation(out, certErr, digestErr, edits, laterSigs, signingUpdates);

    pdf_obj* value = pdf_dict_get(ctx, field, PDF_NAME(V));
    if (!value) {
        value = field;
    }
    // ignored for document timestamps (ETSI EN 319 142-1 5.4.3)
    if (!SubFilterIsDocTimeStamp(SigSubFilter(ctx, value))) {
        AppendSigDictText(ctx, out, value, StrL("reason"), PDF_NAME(Reason));
        AppendSigDictText(ctx, out, value, StrL("location"), PDF_NAME(Location));
        AppendSigDictText(ctx, out, value, StrL("contact"), PDF_NAME(ContactInfo));
    }
    AppendSigCertification(ctx, out, value);
}
#endif

#if OS_WIN || OS_DARWIN || defined(SUMATRA_HAVE_OPENSSL)
// the platform's signature verifier: CryptoAPI, Security.framework or OpenSSL
static pdf_pkcs7_verifier* NewPkcs7Verifier(fz_context* ctx) {
#if OS_WIN
    return pkcs7_windows_new_verifier(ctx);
#elif OS_DARWIN
    return pkcs7_mac_new_verifier(ctx);
#else
    return pkcs7_openssl_new_verifier(ctx);
#endif
}
#endif

static TempStr GetSignatures(EngineMupdf* e, PdfSigResult* res) {
#if OS_WIN || OS_DARWIN || defined(SUMATRA_HAVE_OPENSSL)
    pdf_document* pdfdoc = e->pdfdoc;
    if (!pdfdoc) {
        return {};
    }
    fz_context* ctx = e->Ctx();
    str::Builder sigs;
    pdf_pkcs7_verifier* verifier = nullptr;
    Vec<pdf_obj*> fields;
#if OS_WIN
    void* eutlList = nullptr;
    pkcs7_windows_rev_data* docRev = nullptr;
    fz_var(eutlList);
    fz_var(docRev);
#endif
    fz_var(verifier);
    fz_try(ctx) {
        CollectSignatureFields(ctx, pdfdoc, fields);
        if (len(fields) > 0) {
            verifier = NewPkcs7Verifier(ctx);
#if OS_WIN
            eutlList = gEutlLookup ? gEutlLookup->open() : nullptr;
            docRev = LoadDssRevocation(ctx, pdfdoc);
            bool hasDss = PdfHasDssRevocation(ctx, pdfdoc);
            bool hasDocTs = false;
            for (pdf_obj* field : fields) {
                pdf_obj* v = pdf_dict_get(ctx, field, PDF_NAME(V));
                if (SubFilterIsDocTimeStamp(SigSubFilter(ctx, v ? v : field))) {
                    hasDocTs = true;
                    break;
                }
            }
            int sigNo = 0;
            for (pdf_obj* field : fields) {
                ++sigNo;
                int pageNo = PageNoForSigField(ctx, pdfdoc, field);
                AppendSignatureFieldInfo(ctx, sigs, verifier, pdfdoc, field, sigNo, pageNo, hasDss, hasDocTs,
                                         LaterSignatures(ctx, pdfdoc, fields, field), eutlList, fields, docRev, res);
            }
#else
            for (int i = 0; i < len(fields); i++) {
                AppendOpenSslSigText(ctx, sigs, verifier, pdfdoc, fields[i], i + 1,
                                     LaterSignatures(ctx, pdfdoc, fields, fields[i]));
            }
#endif
        }
    }
    fz_always(ctx) {
        for (pdf_obj* field : fields) {
            pdf_drop_obj(ctx, field);
        }
        pdf_drop_verifier(ctx, verifier);
#if OS_WIN
        if (gEutlLookup && eutlList) {
            gEutlLookup->close(eutlList);
        }
        pkcs7_windows_rev_free(docRev);
#endif
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return len(sigs) > 0 ? str::DupTemp(ToStr(sigs)) : TempStr{};
#else
    (void)e;
    return {};
#endif
}

PdfSigCheck::~PdfSigCheck() {
    str::Free(signer);
    str::Free(certError);
}

// each signature field: signed?, by whom, are the signed bytes intact, is the
// signer's certificate trusted, was the file changed after. With the
// platform's verifier, so on every platform that has one
bool EngineMupdfVerifySignatures(EngineBase* engine, Vec<PdfSigCheck*>& out) {
#if OS_WIN || OS_DARWIN || defined(SUMATRA_HAVE_OPENSSL)
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc) {
        return false;
    }
    fz_context* ctx = e->Ctx();
    pdf_document* doc = e->pdfdoc;
    ScopedRecursiveMutex scope(&e->docLock);
    pdf_pkcs7_verifier* verifier = nullptr;
    Vec<pdf_obj*> fields;
    StrVec parts;
    str::Builder signer;
    bool ok = true;
    fz_var(verifier);
    fz_var(ok);
    fz_try(ctx) {
        verifier = NewPkcs7Verifier(ctx);
        CollectSignatureFields(ctx, doc, fields);
        for (pdf_obj* field : fields) {
            auto* c = new PdfSigCheck();
            VecAppend(out, c);
            c->pageNo = PageNoForSigField(ctx, doc, field);
            c->isSigned = pdf_signature_is_signed(ctx, doc, field);
            if (!c->isSigned) {
                continue;
            }
            pdf_obj* value = pdf_dict_get(ctx, field, PDF_NAME(V));
            c->isTimestamp = SubFilterIsDocTimeStamp(SigSubFilter(ctx, value ? value : field));
            pdf_pkcs7_distinguished_name* name = pdf_signature_get_signatory(ctx, verifier, doc, field);
            if (name) {
                char* formatted = pdf_signature_format_distinguished_name(ctx, name);
                // without the parts the certificate leaves empty ("o=, ou=")
                parts.Reset();
                signer.Reset();
                Split(&parts, Str(formatted ? formatted : ""), StrL(", "), true);
                for (Str part : parts) {
                    if (!str::EndsWith(part, StrL("="))) {
                        signer.Append(fmt("%s%s", len(signer) > 0 ? StrL(", ") : StrL(""), part));
                    }
                }
                c->signer = str::Dup(ToStr(signer));
                fz_free(ctx, formatted);
                pdf_signature_drop_distinguished_name(ctx, name);
            }
            pdf_signature_error certErr = pdf_check_certificate(ctx, verifier, doc, field);
            c->digestOk = pdf_check_digest(ctx, verifier, doc, field) == PDF_SIGNATURE_ERROR_OKAY;
            c->certOk = certErr == PDF_SIGNATURE_ERROR_OKAY;
            if (!c->certOk) {
                c->certError = str::Dup(Str(pdf_signature_error_description(certErr)));
            }
            c->changedAfter = pdf_signature_incremental_change_since_signing(ctx, doc, field) != 0;
        }
    }
    fz_always(ctx) {
        for (pdf_obj* field : fields) {
            pdf_drop_obj(ctx, field);
        }
        pdf_drop_verifier(ctx, verifier);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        ok = false;
    }
    return ok;
#else
    (void)engine;
    (void)out;
    return false;
#endif
}

void EngineMupdf::GetProperties(Props& propsOut) {
    EngineBase::GetProperties(propsOut);

    auto* ctx = Ctx();
    ScopedRecursiveMutex ctxScope(&docLock);

    TempStr val = LookupMetadataTemp(ctx, _doc, StrL("info:Keywords"));
    if (len(val) == 0 && pdfInfo) {
        pdf_obj* obj = pdf_dict_gets(ctx, pdfInfo, "Keywords");
        if (obj) {
            TempWStr ws = PdfToWStrTemp(ctx, obj);
            PdfCleanStringInPlace(ws);
            val = ToUtf8Temp(ws);
        }
    }
    if (val) {
        AddProp(propsOut, DocProp::Keywords, val);
    }

    val = LookupMetadataTemp(ctx, _doc, StrL("encryption"));
    if (val) {
        AddProp(propsOut, DocProp::Encryption, val);
    }

    TempStr sigs = GetSignatures(this, nullptr);
    if (len(sigs) > 0) {
        AddProp(propsOut, DocProp::Signatures, sigs);
    }

    // for epub files, list all files in the archive
    Str path = FilePath();
    if (path && EngineMupdfIsEpub(this)) {
        for (const PropValue& p : epubSidecarProps) {
            AddProp(propsOut, p.prop, str::DupTemp(p.val));
        }

        // mupdf only exposes the title and the author
        Props epubProps;
        EpubGetMetadata(path, epubProps);
        for (const PropValue& p : epubProps) {
            AddProp(propsOut, p.prop, str::DupTemp(p.val));
        }
        FreeProps(epubProps);

        Archive* zip = OpenEpubArchive(path);
        if (zip) {
            str::Builder filesStr;
            const auto& fileInfos = zip->GetFileInfos();
            int n = len(fileInfos);
            for (int i = 0; i < n; i++) {
                auto* fi = fileInfos[i];
                if (len(fi->name) == 0) {
                    continue;
                }
                filesStr.AppendChar('\n');
                filesStr.Append(fi->name);
            }
            AddProp(propsOut, DocProp::Files, str::DupTemp(ToStr(filesStr)));
            delete zip;
        }
    }
}

static Str ReadPdfStreamData(EngineMupdf* e) {
    auto* ctx = e->Ctx();
    Str res;
    ScopedRecursiveMutex scope(&e->docLock);

    fz_var(res);
    fz_try(ctx) {
        res = FzExtractStreamData(ctx, e->pdfdoc->file);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        res = {};
    }

    return res;
}

Str EngineMupdf::GetFileData() {
    if (isOfficePreview) {
        return file::ReadFile(FilePath());
    }
    if (!pdfdoc) {
        return {};
    }
    Str res = ReadPdfStreamData(this);
    if (len(res) > 0) {
        return res;
    }

    auto path = FilePath();
    if (len(path) == 0) {
        return {};
    }
    return file::ReadFile(path);
}

bool EngineMupdf::SaveFileAs(Str dstPath) {
    Str d = GetFileData();
    if (len(d) > 0) {
        bool ok = file::WriteFile(dstPath, d);
        str::Free(d);
        return ok;
    }
    auto srcPath = FilePath();
    if (len(srcPath) == 0) {
        return false;
    }
    return file::Copy(dstPath, srcPath, false);
}

extern const pdf_write_options gPdfDefaultWriteOptions = [] {
    pdf_write_options opts{};
    opts.permissions = ~0;
    return opts;
}();

// Count encoded bytes once per stream, including streams shared by pages.
// Classify by reference as font and page content streams can have no Type.
bool EngineMupdfSizeBreakdown(EngineBase* engine, PdfSizeBreakdown& result) {
    auto* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc || e->fileSizeAtLoad <= 0) return false;
    auto* ctx = e->Ctx();
    ScopedRecursiveMutex lock(&e->docLock);
    auto* doc = e->pdfdoc;
    enum class Kind : u8 {
        Other,
        Image,
        Font,
        Content,
        Attachment
    };
    struct StreamInfo {
        i64 size = 0;
        Kind kind = Kind::Other;
    };
    Vec<StreamInfo> streams;
    fz_try(ctx) {
        int n = pdf_count_objects(ctx, doc);
        if (!VecResize(streams, n)) fz_throw(ctx, FZ_ERROR_SYSTEM, "out of memory");
        for (auto& info : streams) info = {};
        auto mark = [&](pdf_obj* ref, Kind kind) {
            int num = pdf_to_num(ctx, ref);
            if (num > 0 && num < n) streams[num].kind = kind;
        };
        for (int i = 1; i < n; i++) {
            if (!pdf_object_exists(ctx, doc, i)) continue;
            auto* entry = pdf_cache_object(ctx, doc, i);
            if (!entry) continue;
            auto* obj = entry->obj;
            if (!pdf_is_dict(ctx, obj)) continue;
            bool stream = entry->stm_ofs > 0 || entry->stm_buf;
            auto* type = pdf_dict_get(ctx, obj, PDF_NAME(Type));
            if (stream) {
                streams[i].size = pdf_dict_get_int64(ctx, obj, PDF_NAME(Length));
                auto* subtype = pdf_dict_get(ctx, obj, PDF_NAME(Subtype));
                if (pdf_name_eq(ctx, type, PDF_NAME(EmbeddedFile)))
                    streams[i].kind = Kind::Attachment;
                else if (pdf_name_eq(ctx, subtype, PDF_NAME(Image)))
                    streams[i].kind = Kind::Image;
                else if (pdf_name_eq(ctx, subtype, PDF_NAME(Form)))
                    streams[i].kind = Kind::Content;
            } else if (pdf_name_eq(ctx, type, PDF_NAME(Page))) {
                auto* c = pdf_dict_get(ctx, obj, PDF_NAME(Contents));
                if (pdf_is_array(ctx, c)) {
                    int count = pdf_array_len(ctx, c);
                    for (int j = 0; j < count; j++) mark(pdf_array_get(ctx, c, j), Kind::Content);
                } else
                    mark(c, Kind::Content);
            } else {
                for (auto* key : {PDF_NAME(FontFile), PDF_NAME(FontFile2), PDF_NAME(FontFile3)})
                    mark(pdf_dict_get(ctx, obj, key), Kind::Font);
                auto* files = pdf_dict_get(ctx, obj, PDF_NAME(EF));
                int count = pdf_dict_len(ctx, files);
                for (int j = 0; j < count; j++) mark(pdf_dict_get_val(ctx, files, j), Kind::Attachment);
            }
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return false;
    }
    result = {};
    result.total = result.other = e->fileSizeAtLoad;
    for (const auto& stream : streams) {
        if (stream.kind == Kind::Other) continue;
        if (stream.size < 0 || stream.size > result.other) return false;
        result.other -= stream.size;
        switch (stream.kind) {
            case Kind::Image:
                result.images += stream.size;
                break;
            case Kind::Font:
                result.fonts += stream.size;
                break;
            case Kind::Content:
                result.content += stream.size;
                break;
            case Kind::Attachment:
                result.attachments += stream.size;
                break;
            default:
                break;
        }
    }
    return true;
}

bool EngineMupdfIsEncrypted(EngineBase* engine) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    return epdf && epdf->pdfdoc && epdf->pdfdoc->crypt;
}

bool EngineMupdfHasRestrictions(EngineBase* engine) {
    return EngineMupdfIsEncrypted(engine) && AsEngineMupdf(engine)->hasRestrictions;
}

constexpr int kPdfCryptKeyLen = 32;

//--- saving a file whose bytes are in memory (discussion #6256)

// the file on disk is still the one we loaded
static bool FileUnchangedSinceLoad(EngineMupdf* e, Str path) {
    if (e->fileSizeAtLoad < 0 || file::GetSize(path) != e->fileSizeAtLoad) {
        return false;
    }
    FILETIME t = file::GetModificationTime(path);
    return FileTimeEq(t, e->fileTimeAtLoad);
}

// The password for a tool re-opening srcPath, the file the engine has open: the
// engine's key, since one remembered in file history comes without a password.
// Empty when none is needed or the key may no longer fit the file.
TempStr EngineMupdfToolPasswordTemp(EngineBase* engine, Str srcPath) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->isPasswordProtected || !e->pdfdoc || !str::EqI(e->FilePath(), srcPath)) {
        return str::DupTemp(StrL(""));
    }
    if (!FileUnchangedSinceLoad(e, srcPath)) {
        logf("EngineMupdfToolPasswordTemp: '%s' changed since it was opened\n", srcPath);
        return str::DupTemp(StrL(""));
    }
    ScopedRecursiveMutex scope(&e->docLock);
    u8* key = pdf_crypt_key(e->Ctx(), e->pdfdoc->crypt);
    return fmt("%s%s", StrL(PDF_RAW_KEY_PASSWORD_PREFIX), str::MemToHexTemp(Str((char*)key, kPdfCryptKeyLen)));
}

// Point the document at the whole file in memory. Takes the locks every
// page-reading path takes, in the same order, so no thread is mid-read.
static bool SwapDocFileToMemory(EngineMupdf* e, fz_buffer* bytes) {
    auto* ctx = e->Ctx();
    ScopedRecursiveMutex pagesScope(&e->pagesLock);
    ScopedMutex renderScope(&e->renderLock);
    ScopedRecursiveMutex docScope(&e->docLock);
    pdf_document* doc = e->pdfdoc;
    if (!doc || e->fileBytes || (i64)bytes->len != doc->file_size) {
        return false;
    }
    fz_stream* stm = nullptr;
    fz_try(ctx) {
        stm = fz_open_buffer(ctx, bytes);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    if (!stm) {
        return false;
    }
    // streams opened from the old one keep their own reference to it
    fz_drop_stream(ctx, doc->file);
    doc->file = stm;
    e->fileBytes = fz_keep_buffer(ctx, bytes);
    return true;
}

// data is the whole file, read after load; call on the UI thread
static bool UseFileBytes(EngineMupdf* e, Str data) {
    if (len(data) == 0 || e->fileBytes || (i64)len(data) != e->fileSizeAtLoad ||
        !FileUnchangedSinceLoad(e, e->FilePath())) {
        return false;
    }
    auto* ctx = e->Ctx();
    fz_buffer* buf = FzBufferFromData(ctx, (u8*)data.s, len(data));
    if (!buf) {
        return false;
    }
    bool ok = SwapDocFileToMemory(e, buf);
    fz_drop_buffer(ctx, buf);
    return ok;
}

// reads the whole file, logging how long the drive took
static Str ReadFileLogged(Str path, Str why) {
    auto timeStart = TimeGet();
    Str data = file::ReadFile(path);
    double ms = TimeSinceInMs(timeStart);
    double mbPerSec = ms > 0 ? ((double)len(data) / (1024.0 * 1024.0)) / (ms / 1000.0) : 0;
    logf("ReadFileLogged(%s): '%s', %d MB in %.1f ms (%.1f MB/s) from %s\n", why, path, len(data) >> 20, ms, mbPerSec,
         path::StorageInfoTemp(path));
    return data;
}

struct FileBytesLoad {
    EngineMupdf* engine = nullptr;
    Str path;
    Str data;
};

static void FileBytesLoaded(FileBytesLoad* d) {
    bool ok = UseFileBytes(d->engine, d->data);
    logf("FileBytesLoaded: '%s', in memory: %d\n", d->path, (int)ok);
    str::Free(d->data);
    str::Free(d->path);
    AtomicIntDec(&gDangerousThreadCount);
    d->engine->Release();
    delete d;
}

static void FileBytesLoadThread(FileBytesLoad* d) {
    d->data = ReadFileLogged(d->path, StrL("first change"));
    auto fn = MkFunc0(FileBytesLoaded, d);
    uitask::Post(fn, "FileBytesLoaded");
}

// On the first change of a document read from disk on demand (a big file),
// read the whole file in the background: saving then compares against memory
// instead of re-reading the file, which takes seconds on a slow drive
static void StartLoadingFileBytes(EngineMupdf* e) {
    if (!e->pdfdoc || e->fileBytes || e->fileBytesLoadStarted || e->fileSizeAtLoad <= 0) {
        return;
    }
    e->fileBytesLoadStarted = true;
    auto* d = new FileBytesLoad;
    d->engine = e;
    d->path = str::Dup(e->FilePath());
    e->AddRef();
    AtomicIntInc(&gDangerousThreadCount);
    auto fn = MkFunc0(FileBytesLoadThread, d);
    ThreadHandle th = StartThread(fn, StrL("LoadFileBytes"));
    if (!th) {
        str::Free(d->path);
        delete d;
        AtomicIntDec(&gDangerousThreadCount);
        e->Release();
        return;
    }
    SafeCloseThreadHandle(&th);
}

// An incremental save first checks that the file still holds the document's
// original bytes (MuPDF reads the whole file back, 4 KB at a time), then
// appends. This output answers that check from memory, so the drive only sees
// the appended bytes.
#if OS_WIN
struct AppendOutput {
    HANDLE h = INVALID_HANDLE_VALUE;
    fz_buffer* original = nullptr;
};

static void AppendOutWrite(fz_context* ctx, void* state, const void* data, size_t n) {
    auto* s = (AppendOutput*)state;
    DWORD written = 0;
    if (!WriteFile(s->h, data, (DWORD)n, &written, nullptr) || written != (DWORD)n) {
        fz_throw(ctx, FZ_ERROR_SYSTEM, "cannot write file: error %d", (int)GetLastError());
    }
}

static void AppendOutSeek(fz_context* ctx, void* state, int64_t offset, int whence) {
    auto* s = (AppendOutput*)state;
    DWORD method = FILE_BEGIN;
    if (whence == SEEK_CUR) {
        method = FILE_CURRENT;
    } else if (whence == SEEK_END) {
        method = FILE_END;
    }
    LARGE_INTEGER off;
    off.QuadPart = offset;
    if (!SetFilePointerEx(s->h, off, nullptr, method)) {
        fz_throw(ctx, FZ_ERROR_SYSTEM, "cannot seek file: error %d", (int)GetLastError());
    }
}

static int64_t AppendOutTell(fz_context* ctx, void* state) {
    auto* s = (AppendOutput*)state;
    LARGE_INTEGER zero{};
    LARGE_INTEGER pos{};
    if (!SetFilePointerEx(s->h, zero, &pos, FILE_CURRENT)) {
        fz_throw(ctx, FZ_ERROR_SYSTEM, "cannot tell file position: error %d", (int)GetLastError());
    }
    return pos.QuadPart;
}

static void AppendOutTruncate(fz_context* ctx, void* state) {
    auto* s = (AppendOutput*)state;
    if (!SetEndOfFile(s->h)) {
        fz_throw(ctx, FZ_ERROR_SYSTEM, "cannot truncate file: error %d", (int)GetLastError());
    }
}

static void AppendOutClose(fz_context* ctx, void* state) {
    auto* s = (AppendOutput*)state;
    BOOL ok = CloseHandle(s->h);
    s->h = INVALID_HANDLE_VALUE;
    if (!ok) {
        fz_throw(ctx, FZ_ERROR_SYSTEM, "cannot close file: error %d", (int)GetLastError());
    }
}

static bool AppendOutOpen(AppendOutput* s, Str path) {
    DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    s->h = CreateFileW(CWStrTemp(path), GENERIC_READ | GENERIC_WRITE, share, nullptr, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, nullptr);
    return s->h != INVALID_HANDLE_VALUE;
}

static bool AppendOutIsOpen(AppendOutput* s) {
    return s->h != INVALID_HANDLE_VALUE;
}

static void AppendOutAbandon(AppendOutput* s) {
    CloseHandle(s->h);
    s->h = INVALID_HANDLE_VALUE;
}

static int AppendOutLastError() {
    return (int)GetLastError();
}
#else
// ng: the same output over a file descriptor
struct AppendOutput {
    int fd = -1;
    fz_buffer* original = nullptr;
};

static void AppendOutWrite(fz_context* ctx, void* state, const void* data, size_t n) {
    auto* s = (AppendOutput*)state;
    const u8* p = (const u8*)data;
    while (n > 0) {
        ssize_t written = write(s->fd, p, n);
        if (written <= 0) {
            fz_throw(ctx, FZ_ERROR_SYSTEM, "cannot write file: error %d", errno);
        }
        p += written;
        n -= (size_t)written;
    }
}

static void AppendOutSeek(fz_context* ctx, void* state, int64_t offset, int whence) {
    auto* s = (AppendOutput*)state;
    if (lseek(s->fd, (off_t)offset, whence) < 0) {
        fz_throw(ctx, FZ_ERROR_SYSTEM, "cannot seek file: error %d", errno);
    }
}

static int64_t AppendOutTell(fz_context* ctx, void* state) {
    auto* s = (AppendOutput*)state;
    off_t pos = lseek(s->fd, 0, SEEK_CUR);
    if (pos < 0) {
        fz_throw(ctx, FZ_ERROR_SYSTEM, "cannot tell file position: error %d", errno);
    }
    return (int64_t)pos;
}

static void AppendOutTruncate(fz_context* ctx, void* state) {
    auto* s = (AppendOutput*)state;
    off_t pos = lseek(s->fd, 0, SEEK_CUR);
    if (pos < 0 || ftruncate(s->fd, pos) != 0) {
        fz_throw(ctx, FZ_ERROR_SYSTEM, "cannot truncate file: error %d", errno);
    }
}

static void AppendOutClose(fz_context* ctx, void* state) {
    auto* s = (AppendOutput*)state;
    int res = close(s->fd);
    s->fd = -1;
    if (res != 0) {
        fz_throw(ctx, FZ_ERROR_SYSTEM, "cannot close file: error %d", errno);
    }
}

static bool AppendOutOpen(AppendOutput* s, Str path) {
    s->fd = open(CStrTemp(path), O_RDWR);
    return s->fd >= 0;
}

static bool AppendOutIsOpen(AppendOutput* s) {
    return s->fd >= 0;
}

static void AppendOutAbandon(AppendOutput* s) {
    close(s->fd);
    s->fd = -1;
}

static int AppendOutLastError() {
    return errno;
}
#endif

static fz_stream* AppendOutAsStream(fz_context* ctx, void* state) {
    auto* s = (AppendOutput*)state;
    return fz_open_buffer(ctx, s->original);
}
// throws like pdf_save_document()
static void SaveIncrementalFromMemory(EngineMupdf* e, Str path, const pdf_write_options* opts) {
    auto* ctx = e->Ctx();
    AppendOutput state;
    state.original = e->fileBytes;
    if (!AppendOutOpen(&state, path)) {
        fz_throw(ctx, FZ_ERROR_SYSTEM, "cannot open file for writing: error %d", AppendOutLastError());
    }
    fz_output* out = nullptr;
    fz_var(out);
    fz_try(ctx) {
        out = fz_new_output(ctx, 64 * 1024, &state, AppendOutWrite, AppendOutClose, nullptr);
        out->seek = AppendOutSeek;
        out->tell = AppendOutTell;
        out->truncate = AppendOutTruncate;
        out->as_stream = AppendOutAsStream;
        pdf_write_document(ctx, e->pdfdoc, out, opts);
        fz_close_output(ctx, out);
    }
    fz_always(ctx) {
        fz_drop_output(ctx, out);
        if (AppendOutIsOpen(&state)) {
            AppendOutAbandon(&state);
        }
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

// why an incremental save of path can't compare against memory, {} if it can.
static Str WhyNotSaveFromMemory(EngineMupdf* e, const ScopedRecursiveMutex& scope, Str path,
                                const pdf_write_options& opts) {
    RequireLock(scope, &e->docLock);
    pdf_document* doc = e->pdfdoc;
    if (!opts.do_incremental) {
        return StrL("not incremental");
    }
    if (!str::Eq(path, e->FilePath())) {
        return StrL("other file");
    }
    if (!e->fileBytes || (i64)e->fileBytes->len != doc->file_size) {
        return StrL("not in memory");
    }
    // pdf_write_document() doesn't apply the bias pdf_save_document() does
    if (doc->bias != 0) {
        return StrL("leading garbage");
    }
    // signing reads the new file back through the output
    if (pdf_has_unsaved_sigs(e->Ctx(), doc)) {
        return StrL("signatures");
    }
    if (!FileUnchangedSinceLoad(e, path)) {
        return StrL("changed on disk");
    }
    return {};
}

// re-save current pdf document using mupdf (as opposed to just saving the data)
// this is used after the PDF was modified by the user (e.g. by adding / changing
// annotations).
// if filePath is not given, we save under the same name
// TODO: if the file is locked, this might fail.
bool EngineMupdfSaveUpdated(EngineBase* engine, Str path, const ShowErrorCb& showErrorFunc) {
    ReportIf(!engine);
    if (!engine) {
        return false;
    }
    EngineMupdf* epdf = AsEngineMupdf(engine);
    if (!epdf || !epdf->pdfdoc || epdf->isOfficePreview) {
        return false;
    }
    if (!EngineHasUnsavedAnnotations(engine)) {
        return false;
    }

    auto timeStart = TimeGet();
    Str currPath = engine->FilePath();
    if (len(path) == 0) {
        path = currPath;
    }
    auto* ctx = epdf->Ctx();
    // the first change started reading the file; finish now if it hasn't.
    // Before docLock: the swap takes pagesLock first
    bool inPlace = str::Eq(path, currPath);
    if (inPlace && !epdf->fileBytes && epdf->fileSizeAtLoad > 0 && pdf_can_be_saved_incrementally(ctx, epdf->pdfdoc)) {
        Str data = ReadFileLogged(path, StrL("save"));
        UseFileBytes(epdf, data);
        str::Free(data);
    }
    ScopedRecursiveMutex scope(&epdf->docLock);

    pdf_write_options save_opts{};
    save_opts = gPdfDefaultWriteOptions;
    // TODO: if saving to a new file, don't do incremental and linearlize?
    // save_opts.do_linear = 1;
    save_opts.do_incremental = pdf_can_be_saved_incrementally(ctx, epdf->pdfdoc);
    save_opts.do_compress = 1;
    save_opts.do_compress_images = 1;
    save_opts.do_compress_fonts = 1;
    if (epdf->pdfdoc->redacted) {
        save_opts.do_garbage = 1;
    }

    Str whyNotFromMemory = WhyNotSaveFromMemory(epdf, scope, path, save_opts);
    bool fromMemory = len(whyNotFromMemory) == 0;
    bool ok = false;
    fz_var(ok);
    fz_try(ctx) {
        if (fromMemory) {
            SaveIncrementalFromMemory(epdf, path, &save_opts);
        } else {
            pdf_save_document(ctx, epdf->pdfdoc, CStrTemp(path), &save_opts);
        }
        ok = true;
        auto dur = TimeSinceInMs(timeStart);
        i64 size = file::GetSize(path);
        logf("Saved annotations to '%s' in %.2f ms, incremental: %d, from memory: %d%s%s, %d MB on %s\n", path, dur,
             save_opts.do_incremental, (int)fromMemory, fromMemory ? StrL("") : StrL(", because: "), whyNotFromMemory,
             (int)(size >> 20), path::StorageInfoTemp(path));
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        const char* mupdfErr = fz_caught_message(ctx);
        logf("Saving '%s' failed with: '%s'\n", path, Str(mupdfErr));
        if (showErrorFunc.IsValid()) {
            showErrorFunc.Call(Str(mupdfErr));
        }
    }

    // note: this should be short-lived as we should re-load the file
    if (ok) {
        epdf->modifiedAnnotations = false;
        // undoing back to here means the file on disk matches again
        epdf->savedUndoPos = EngineMupdfUndoPos(epdf, nullptr);
    }
    return ok;
}

bool EngineMupdfSetInfo(EngineBase* engine, Str key, Str value) {
    auto* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc) {
        return false;
    }
    auto* ctx = e->Ctx();
    ScopedRecursiveMutex scope(&e->docLock);
    fz_try(ctx) {
        fz_set_metadata(ctx, e->_doc, CStrTemp(key), CStrTemp(value));
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return false;
    }
    return true;
}

// A set of drawings often uses one custom prefix per page. The toolbar
// hides those labels, but they identify sheets across revisions.
void EngineMupdfIncludeCustomPageLabels(EngineBase* engine) {
    auto* e = AsEngineMupdf(engine);
    if (e && e->pdfdoc && !e->pageLabels) {
        ScopedRecursiveMutex scope(&e->docLock);
        LoadPdfPageLabels(e, scope, true);
    }
}

static void ReadLabelSections(fz_context* ctx, EngineMupdf* e, Vec<PageLabelInfo>& sections) {
    auto* tree = pdf_dict_getp(ctx, pdf_trailer(ctx, e->pdfdoc), "Root/PageLabels");
    BuildPageLabelRec(ctx, tree, e->PageCount(), sections, 0);
    VecSort(sections, CmpPageLabelInfo);
}

static PdfLabelRange LabelSectionTemp(fz_context* ctx, const Vec<PageLabelInfo>& sections, int page, int count) {
    PdfLabelRange range;
    range.last = count;
    pdf_obj* prefix = nullptr;
    for (const auto& section : sections) {
        if (section.startAt > page) {
            range.last = section.startAt - 1;
            break;
        }
        range.first = section.startAt;
        range.start = section.countFrom;
        range.style = len(section.type) ? section.type.s[0] : 0;
        prefix = section.prefix;
    }
    range.prefix = PdfToUtf8Temp(ctx, prefix);
    return range;
}

PdfLabelRange EngineMupdfLabelRangeTemp(EngineBase* engine, int page) {
    auto* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc) return {};
    ScopedRecursiveMutex scope(&e->docLock);
    auto* ctx = e->Ctx();
    Vec<PageLabelInfo> sections;
    PdfLabelRange range;
    fz_try(ctx) {
        ReadLabelSections(ctx, e, sections);
        range = LabelSectionTemp(ctx, sections, page, e->PageCount());
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return {};
    }
    return range;
}

TempStr PdfPageLabelTemp(const PdfLabelRange& range, int page) {
    if (range.style == '-') return fmt("%d", page);
    return FormatPageLabelTemp(Str(&range.style, 1), range.start + (page - range.first), range.prefix);
}

bool EngineMupdfSetPageLabels(EngineBase* engine, const PdfLabelRange& range) {
    auto* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc || range.first < 1 || range.first > e->PageCount() || range.last > e->PageCount() ||
        range.start < 1) {
        return false;
    }
    ScopedRecursiveMutex scope(&e->docLock);
    auto* ctx = e->Ctx();
    auto* doc = e->pdfdoc;
    Vec<PageLabelInfo> sections;
    fz_try(ctx) {
        if (range.style == '-' && range.first == 1 && range.last == e->PageCount()) {
            pdf_begin_operation(ctx, doc, "Reset page labels");
            fz_try(ctx) {
                pdf_dict_del(ctx, pdf_dict_get(ctx, pdf_trailer(ctx, doc), PDF_NAME(Root)), PDF_NAME(PageLabels));
                pdf_end_operation(ctx, doc);
            }
            fz_catch(ctx) {
                pdf_abandon_operation(ctx, doc);
                fz_rethrow(ctx);
            }
        } else {
            if (range.last) {
                ReadLabelSections(ctx, e, sections);
                // Install the continuation before replacing its original rule.
                if (range.last < e->PageCount()) {
                    auto after = LabelSectionTemp(ctx, sections, range.last + 1, e->PageCount());
                    if (range.restart) {
                        pdf_set_page_labels(ctx, doc, range.last, PDF_PAGE_LABEL_DECIMAL, nullptr, 1);
                    } else if (after.first <= range.last) {
                        int start = after.start + (range.last + 1 - after.first);
                        pdf_set_page_labels(ctx, doc, range.last, (pdf_page_label_style)after.style,
                                            CStrTemp(after.prefix), start);
                    }
                }
                for (int i = len(sections) - 1; i >= 0; i--) {
                    int page = sections[i].startAt;
                    if (page > range.first && page <= range.last) pdf_delete_page_labels(ctx, doc, page - 1);
                }
            }
            auto style = range.style == '-' ? PDF_PAGE_LABEL_DECIMAL : (pdf_page_label_style)range.style;
            pdf_set_page_labels(ctx, doc, range.first - 1, style, CStrTemp(range.prefix), range.start);
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return false;
    }
    return true;
}

bool EngineMupdfAddLink(EngineBase* engine, int pageNo, RectF box, Str uri) {
    struct Link {
        RectF box;
        Str uri;
    } link{box, uri};
    auto add = [](fz_context* ctx, pdf_page* page, void* data) {
        auto* l = (Link*)data;
        fz_link* created = pdf_create_link(ctx, page, ToFzRect(l->box), CStrTemp(l->uri));
        if (!created) {
            return false;
        }
        fz_drop_link(ctx, created);
        return true;
    };
    return EngineMupdfWithPdfPage(engine, pageNo, "Add link", add, &link);
}

// Write a standalone (non-incremental) copy of the live PDF, including
// unsaved annotations, without marking the document clean. Used so tools
// that re-open the file from disk (bake) see the current session (issue #5977).
bool EngineMupdfSaveCopy(EngineBase* engine, Str path) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    if (!epdf || !epdf->pdfdoc || len(path) == 0) {
        return false;
    }
    if (epdf->isOfficePreview && (!str::EndsWithI(path, StrL(".pdf")) || path::IsSame(path, epdf->FilePath()))) {
        return false;
    }
    auto* ctx = epdf->Ctx();
    ScopedRecursiveMutex scope(&epdf->docLock);
    pdf_write_options save_opts{};
    save_opts = gPdfDefaultWriteOptions;
    save_opts.do_incremental = 0;
    save_opts.do_compress = 1;
    if (epdf->pdfdoc->redacted) {
        save_opts.do_garbage = 1;
    }
    bool ok = false;
    fz_try(ctx) {
        pdf_save_document(ctx, epdf->pdfdoc, CStrTemp(path), &save_opts);
        ok = true;
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        logf("EngineMupdfSaveCopy: saving '%s' failed: '%s'\n", path, Str(fz_caught_message(ctx)));
    }
    return ok;
}

// PDF bytes of a string in the stamp font's WinAnsi encoding, (escaped) for a
// PDF string; false if it has a character WinAnsi lacks
static bool StampTextToWinAnsi(Str text, str::Builder& out, Vec<int>& codepoints) {
    const u8* p = (const u8*)text.s;
    const u8* end = p + len(text);
    while (p < end) {
        int n = utf8RuneLen(p);
        if (n < 1 || p + n > end) {
            return false;
        }
        int cp = p[0];
        if (n == 2) {
            cp = ((p[0] & 0x1f) << 6) | (p[1] & 0x3f);
        } else if (n == 3) {
            cp = ((p[0] & 0x0f) << 12) | ((p[1] & 0x3f) << 6) | (p[2] & 0x3f);
        } else if (n == 4) {
            cp = ((p[0] & 0x07) << 18) | ((p[1] & 0x3f) << 12) | ((p[2] & 0x3f) << 6) | (p[3] & 0x3f);
        }
        p += n;
        int b = cp < 0x80 ? cp : fz_windows_1252_from_unicode(cp);
        if (b <= 0) {
            return false;
        }
        VecAppend(codepoints, cp);
        if (b == '(' || b == ')' || b == '\\') {
            out.AppendChar('\\');
            out.AppendChar((char)b);
        } else if (b < 0x20 || b >= 0x80) {
            out.Append(fmt("\\%03o", b));
        } else {
            out.AppendChar((char)b);
        }
    }
    return len(codepoints) > 0;
}

// pdf_page_obj's resource dictionary of `type` (Font, ExtGState), made a
// dictionary of the page itself if it was inherited or missing
static pdf_obj* PageResourceDict(fz_context* ctx, pdf_document* doc, pdf_obj* pageObj, pdf_obj* type) {
    pdf_obj* res = pdf_dict_get(ctx, pageObj, PDF_NAME(Resources));
    if (!res) {
        pdf_obj* inherited = pdf_dict_get_inheritable(ctx, pageObj, PDF_NAME(Resources));
        res = inherited ? pdf_copy_dict(ctx, inherited) : pdf_new_dict(ctx, doc, 2);
        pdf_dict_put_drop(ctx, pageObj, PDF_NAME(Resources), res);
    }
    pdf_obj* dict = pdf_dict_get(ctx, res, type);
    if (!dict) {
        dict = pdf_dict_put_dict(ctx, res, type, 2);
    }
    return dict;
}

// a stamp whose text Helvetica can't show (Thai, Arabic, Zażółć) is laid out by
// mupdf's HTML engine at this size: system fonts, shaped, right to left
constexpr float kStampStoryEm = 100;
// the story's frame: wide enough that one line never wraps
constexpr float kStampStoryDx = 100000;
constexpr float kStampStoryDy = 1000;

// a PDF text string of `s`, UTF-16BE in hex: <FEFF...>
static TempStr PdfTextStringHexTemp(fz_context* ctx, Str s) {
    str::Builder out;
    out.Append(StrL("<FEFF"));
    const char* p = CStrTemp(s);
    while (*p) {
        int c = 0;
        p += fz_chartorune(&c, p);
        if (c >= 0x10000) {
            c -= 0x10000;
            out.Append(fmt("%04X%04X", 0xd800 + (c >> 10), 0xdc00 + (c & 0x3ff)));
        } else {
            out.Append(fmt("%04X", c));
        }
    }
    out.AppendChar('>');
    return ToStrTemp(out);
}

// where a story's line is, at kStampStoryEm, y down; x1 < x0 when empty
struct StampLine {
    float x0 = 1e9f;
    float x1 = -1e9f;
    float baseline = 0;
};

// the stamp's text drawn by mupdf's HTML engine into a display list
static fz_display_list* StampStoryList(fz_context* ctx, const PdfStamp& st, StampLine* line) {
    str::Builder html;
    html.Append(StrL("<p>"));
    const char* p = st.text.s;
    for (int i = 0; i < len(st.text); i++) {
        char c = p[i];
        if (c == '&') {
            html.Append(StrL("&amp;"));
        } else if (c == '<') {
            html.Append(StrL("&lt;"));
        } else if (c == '>') {
            html.Append(StrL("&gt;"));
        } else {
            html.AppendChar(c);
        }
    }
    html.Append(StrL("</p>"));
    TempStr css =
        fmt("@page{margin:0} body{margin:0} p{margin:0;white-space:pre;font-family:sans-serif;"
            "color:#%02x%02x%02x}",
            (int)st.r, (int)st.g, (int)st.b);
    fz_buffer* buf = nullptr;
    fz_story* story = nullptr;
    fz_display_list* list = nullptr;
    fz_device* dev = nullptr;
    fz_stext_page* stext = nullptr;
    fz_var(buf);
    fz_var(story);
    fz_var(list);
    fz_var(dev);
    fz_var(stext);
    fz_try(ctx) {
        Str h = ToStr(html);
        buf = fz_new_buffer_from_copied_data(ctx, (const unsigned char*)h.s, (size_t)len(h));
        story = fz_new_story(ctx, buf, CStrTemp(css), kStampStoryEm, nullptr);
        fz_rect frame = fz_make_rect(0, 0, kStampStoryDx, kStampStoryDy);
        fz_place_story(ctx, story, frame, nullptr);
        list = fz_new_display_list(ctx, frame);
        dev = fz_new_list_device(ctx, list);
        fz_draw_story(ctx, story, dev, fz_identity);
        fz_close_device(ctx, dev);
        // the line's extent by advance widths and its baseline, as the
        // Helvetica stamp measures (glyph bounds are the fonts' whole boxes)
        fz_stext_options opts{};
        stext = fz_new_stext_page_from_display_list(ctx, list, &opts);
        for (fz_stext_block* b = stext->first_block; b; b = b->next) {
            if (b->type != FZ_STEXT_BLOCK_TEXT) {
                continue;
            }
            for (fz_stext_line* l = b->u.t.first_line; l; l = l->next) {
                for (fz_stext_char* ch = l->first_char; ch; ch = ch->next) {
                    if (line->x1 < line->x0) {
                        line->baseline = ch->origin.y;
                    }
                    line->x0 = std::min(line->x0, std::min(ch->quad.ll.x, ch->quad.ul.x));
                    line->x1 = std::max(line->x1, std::max(ch->quad.lr.x, ch->quad.ur.x));
                }
            }
        }
    }
    fz_always(ctx) {
        fz_drop_stext_page(ctx, stext);
        fz_drop_device(ctx, dev);
        fz_drop_story(ctx, story);
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        fz_drop_display_list(ctx, list);
        fz_rethrow(ctx);
    }
    return list;
}

// each display list (null: a Helvetica stamp) as a Form XObject: what mupdf's
// PDF writer makes of it. They are made in a scratch document, a page each,
// and its fonts subset there, so only the letters used are embedded, once for
// all stamps, and the document's own fonts aren't touched. An XObject's space
// is the story's flipped: (x, kStampStoryDy - y)
static void StampStoryXObjects(fz_context* ctx, pdf_document* doc, const Vec<fz_display_list*>& lists,
                               Vec<pdf_obj*>& xobjs) {
    fz_rect frame = fz_make_rect(0, 0, kStampStoryDx, kStampStoryDy);
    pdf_document* tmp = nullptr;
    pdf_obj* res = nullptr;
    fz_buffer* contents = nullptr;
    fz_device* dev = nullptr;
    pdf_obj* page = nullptr;
    pdf_graft_map* map = nullptr;
    pdf_obj* docRes = nullptr;
    fz_buffer* subset = nullptr;
    fz_var(tmp);
    fz_var(res);
    fz_var(contents);
    fz_var(dev);
    fz_var(page);
    fz_var(map);
    fz_var(docRes);
    fz_var(subset);
    fz_try(ctx) {
        tmp = pdf_create_document(ctx);
        for (fz_display_list* list : lists) {
            if (!list) {
                continue;
            }
            dev = pdf_page_write(ctx, tmp, frame, &res, &contents);
            fz_run_display_list(ctx, list, dev, fz_identity, frame, nullptr);
            fz_close_device(ctx, dev);
            fz_drop_device(ctx, dev);
            dev = nullptr;
            page = pdf_add_page(ctx, tmp, frame, 0, res, contents);
            pdf_insert_page(ctx, tmp, -1, page);
            pdf_drop_obj(ctx, page);
            page = nullptr;
            pdf_drop_obj(ctx, res);
            res = nullptr;
            fz_drop_buffer(ctx, contents);
            contents = nullptr;
        }
        pdf_subset_fonts(ctx, tmp, 0, nullptr);
        // one map, so the stamps share the fonts in doc too
        map = pdf_new_graft_map(ctx, doc);
        int pageIdx = 0;
        for (int i = 0; i < len(lists); i++) {
            pdf_obj* xobj = nullptr;
            if (lists[i]) {
                pdf_obj* pageObj = pdf_lookup_page_obj(ctx, tmp, pageIdx++);
                subset = pdf_load_stream(ctx, pdf_dict_get(ctx, pageObj, PDF_NAME(Contents)));
                docRes = pdf_graft_mapped_object(ctx, map, pdf_dict_get(ctx, pageObj, PDF_NAME(Resources)));
                xobj = pdf_new_xobject(ctx, doc, frame, fz_identity, docRes, subset);
                pdf_drop_obj(ctx, docRes);
                docRes = nullptr;
                fz_drop_buffer(ctx, subset);
                subset = nullptr;
            }
            VecAppend(xobjs, xobj);
        }
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_buffer(ctx, subset);
        pdf_drop_obj(ctx, docRes);
        pdf_drop_graft_map(ctx, map);
        pdf_drop_obj(ctx, page);
        pdf_drop_obj(ctx, res);
        fz_drop_buffer(ctx, contents);
        pdf_drop_document(ctx, tmp);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

bool EngineMupdfStampText(EngineBase* engine, const Vec<PdfStamp>& stamps, Str* errOut) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc) {
        *errOut = StrL("not a PDF");
        return false;
    }
    auto* ctx = e->Ctx();
    pdf_document* doc = e->pdfdoc;
    ScopedRecursiveMutex pagesScope(&e->pagesLock);
    ScopedRecursiveMutex docScope(&e->docLock);
    fz_font* font = nullptr;
    pdf_obj* fontRef = nullptr;
    bool ok = true;
    bool inOperation = false;
    fz_var(font);
    fz_var(fontRef);
    fz_var(ok);
    fz_var(inOperation);
    // per stamp: its story (null: Helvetica), the story's line and XObject
    Vec<fz_display_list*> lists;
    Vec<StampLine> lines;
    Vec<pdf_obj*> xobjs;
    str::Builder encoded;
    Vec<int> cps;
    fz_try(ctx) {
        // one step of the undo journal the document keeps
        pdf_begin_operation(ctx, doc, "Stamp text");
        inOperation = true;
        font = fz_new_base14_font(ctx, "Helvetica");
        fontRef = pdf_add_simple_font(ctx, doc, font, PDF_SIMPLE_ENCODING_LATIN);
        // text Helvetica can't show is laid out first, so all of it is
        // made into XObjects at once and shares its fonts
        bool anyStory = false;
        for (int i = 0; i < len(stamps) && ok; i++) {
            const PdfStamp& st = stamps[i];
            encoded.Reset();
            VecReset(cps);
            fz_display_list* list = nullptr;
            StampLine line;
            if (!StampTextToWinAnsi(st.text, encoded, cps)) {
                list = StampStoryList(ctx, st, &line);
                anyStory = true;
            }
            VecAppend(lists, list);
            VecAppend(lines, line);
            if (list && line.x1 <= line.x0) {
                *errOut = str::DupTemp(fmt("'%s' has nothing to draw", st.text));
                ok = false;
            }
        }
        if (ok && anyStory) {
            StampStoryXObjects(ctx, doc, lists, xobjs);
        }
        for (int i = 0; i < len(stamps) && ok; i++) {
            const PdfStamp& st = stamps[i];
            encoded.Reset();
            VecReset(cps);
            bool latin = !lists[i];
            if (latin) {
                StampTextToWinAnsi(st.text, encoded, cps);
            }
            const StampLine& line = lines[i];
            pdf_page* page = nullptr;
            fz_var(page);
            fz_try(ctx) {
                page = pdf_load_page(ctx, doc, st.pageNo - 1);
                // the page as it shows: rotated, from its top left, y down
                fz_rect mediabox;
                fz_matrix ctm;
                pdf_page_transform(ctx, page, &mediabox, &ctm);
                fz_rect vis = fz_transform_rect(mediabox, ctm);
                float W = vis.x1 - vis.x0;
                float H = vis.y1 - vis.y0;
                // the text's width in ems
                float em = 0;
                if (latin) {
                    for (int cp : cps) {
                        em += fz_advance_glyph(ctx, font, fz_encode_character(ctx, font, cp), 0);
                    }
                } else {
                    em = (line.x1 - line.x0) / kStampStoryEm;
                }
                float size = st.size;
                bool diagonal = st.pos == PdfStampPos::Diagonal;
                float angle = diagonal ? atan2f(H, W) : 0;
                if (size <= 0) {
                    // a watermark across 60% of the diagonal
                    size = diagonal && em > 0 ? 0.6f * hypotf(W, H) / em : 10;
                }
                float w = em * size;
                // glyph space (y up) into the page as shown (y down), turned
                // counter-clockwise by angle
                float c = cosf(angle), s = sinf(angle);
                fz_point dir = {c, -s};
                fz_point down = {s, c};
                bool top = st.pos == PdfStampPos::TopLeft || st.pos == PdfStampPos::TopCenter ||
                           st.pos == PdfStampPos::TopRight;
                bool left = st.pos == PdfStampPos::TopLeft || st.pos == PdfStampPos::BottomLeft;
                bool right = st.pos == PdfStampPos::TopRight || st.pos == PdfStampPos::BottomRight;
                float m = st.margin;
                pdf_obj* pageObj = page->obj;
                TempStr gsName = fmt("SumatraStampGS%d", i);
                pdf_obj* gs = pdf_new_dict(ctx, doc, 3);
                pdf_dict_put(ctx, gs, PDF_NAME(Type), PDF_NAME(ExtGState));
                pdf_dict_put_real(ctx, gs, PDF_NAME(ca), st.opacity);
                pdf_dict_put_real(ctx, gs, PDF_NAME(CA), st.opacity);
                pdf_dict_puts_drop(ctx, PageResourceDict(ctx, doc, pageObj, PDF_NAME(ExtGState)), CStrTemp(gsName),
                                   pdf_add_object_drop(ctx, doc, gs));
                // where the baseline starts
                fz_point at;
                if (diagonal) {
                    // centered, the baseline a third of the size below the middle
                    at.x = vis.x0 + W / 2 - dir.x * w / 2 + down.x * size * 0.35f;
                    at.y = vis.y0 + H / 2 - dir.y * w / 2 + down.y * size * 0.35f;
                } else {
                    at.x = vis.x0 + (left ? m : right ? W - m - w : (W - w) / 2);
                    at.y = vis.y0 + (top ? m + size * 0.75f : H - m);
                }
                TempStr content;
                if (latin) {
                    fz_matrix text = {c, -s, -s, -c, at.x, at.y};
                    fz_matrix tm = fz_concat(text, fz_invert_matrix(ctm));
                    TempStr fontName = fmt("SumatraStampF%d", i);
                    pdf_dict_puts(ctx, PageResourceDict(ctx, doc, pageObj, PDF_NAME(Font)), CStrTemp(fontName),
                                  fontRef);
                    // the page's own content in q / Q, so what it leaves set
                    // doesn't move or color the stamp
                    content =
                        fmt("\nQ\nq /%s gs %.3f %.3f %.3f rg BT /%s %.2f Tf %.4f %.4f %.4f %.4f %.2f %.2f Tm (%s) Tj "
                            "ET Q\n",
                            gsName, st.r / 255.f, st.g / 255.f, st.b / 255.f, fontName, size, tm.a, tm.b, tm.c, tm.d,
                            tm.e, tm.f, ToStr(encoded));
                } else {
                    // the line's baseline start goes to `at`, turned by angle
                    float k = size / kStampStoryEm;
                    fz_matrix flip = {1, 0, 0, -1, 0, kStampStoryDy};
                    fz_matrix place = {k * c,
                                       -k * s,
                                       k * s,
                                       k * c,
                                       at.x - k * (c * line.x0 + s * line.baseline),
                                       at.y - k * (-s * line.x0 + c * line.baseline)};
                    fz_matrix cm = fz_concat(fz_concat(flip, place), fz_invert_matrix(ctm));
                    TempStr xobjName = fmt("SumatraStampX%d", i);
                    pdf_dict_puts(ctx, PageResourceDict(ctx, doc, pageObj, PDF_NAME(XObject)), CStrTemp(xobjName),
                                  xobjs[i]);
                    // shaped glyphs (a consonant with its mark) map back to
                    // no text, so search and copy read /ActualText instead
                    content =
                        fmt("\nQ\n/Span <</ActualText %s>> BDC q /%s gs %.4f %.4f %.4f %.4f %.2f %.2f cm /%s Do Q "
                            "EMC\n",
                            PdfTextStringHexTemp(ctx, st.text), gsName, cm.a, cm.b, cm.c, cm.d, cm.e, cm.f, xobjName);
                }
                fz_buffer* pre = fz_new_buffer_from_copied_data(ctx, (const unsigned char*)"q\n", 2);
                fz_buffer* post = fz_new_buffer_from_copied_data(ctx, (const unsigned char*)content.s, len(content));
                pdf_obj* preRef = pdf_add_stream(ctx, doc, pre, nullptr, 0);
                pdf_obj* postRef = pdf_add_stream(ctx, doc, post, nullptr, 0);
                fz_drop_buffer(ctx, pre);
                fz_drop_buffer(ctx, post);
                pdf_obj* old = pdf_dict_get(ctx, pageObj, PDF_NAME(Contents));
                pdf_obj* arr = pdf_new_array(ctx, doc, 3);
                pdf_array_push_drop(ctx, arr, preRef);
                if (pdf_is_array(ctx, old)) {
                    for (int k = 0; k < pdf_array_len(ctx, old); k++) {
                        pdf_array_push(ctx, arr, pdf_array_get(ctx, old, k));
                    }
                } else if (old) {
                    pdf_array_push(ctx, arr, old);
                }
                pdf_array_push_drop(ctx, arr, postRef);
                pdf_dict_put_drop(ctx, pageObj, PDF_NAME(Contents), arr);
            }
            fz_always(ctx) {
                fz_drop_page(ctx, (fz_page*)page);
            }
            fz_catch(ctx) {
                fz_rethrow(ctx);
            }
        }
        if (ok) {
            pdf_end_operation(ctx, doc);
        } else {
            pdf_abandon_operation(ctx, doc);
        }
        inOperation = false;
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, fontRef);
        fz_drop_font(ctx, font);
        for (fz_display_list* list : lists) {
            fz_drop_display_list(ctx, list);
        }
        for (pdf_obj* xobj : xobjs) {
            pdf_drop_obj(ctx, xobj);
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        *errOut = str::DupTemp(Str(fz_caught_message(ctx)));
        ok = false;
        if (inOperation) {
            fz_try(ctx) {
                pdf_abandon_operation(ctx, doc);
            }
            fz_catch(ctx) {
                fz_report_error(ctx);
            }
        }
    }
    return ok;
}

// Copy the live PDF, including unsaved edits, before changing page geometry.
static pdf_document* CopyPdfForPageEdit(fz_context* ctx, pdf_document* source) {
    fz_buffer* buf = nullptr;
    fz_output* out = nullptr;
    fz_stream* stm = nullptr;
    pdf_document* copy = nullptr;
    fz_var(buf);
    fz_var(out);
    fz_var(stm);
    fz_var(copy);
    fz_try(ctx) {
        pdf_write_options opts = gPdfDefaultWriteOptions;
        opts.do_incremental = 0;
        buf = fz_new_buffer(ctx, 1024 * 1024);
        out = fz_new_output_with_buffer(ctx, buf);
        pdf_write_document(ctx, source, out, &opts);
        fz_close_output(ctx, out);
        stm = fz_open_buffer(ctx, buf);
        copy = pdf_open_document_with_stream(ctx, stm);
        if (pdf_needs_password(ctx, copy) && source->crypt) {
            Str key((char*)pdf_crypt_key(ctx, source->crypt), kPdfCryptKeyLen);
            TempStr password = fmt("%s%s", StrL(PDF_RAW_KEY_PASSWORD_PREFIX), str::MemToHexTemp(key));
            if (!pdf_authenticate_password(ctx, copy, CStrTemp(password))) {
                fz_throw(ctx, FZ_ERROR_ARGUMENT, "could not unlock the PDF copy");
            }
        }
    }
    fz_always(ctx) {
        fz_drop_stream(ctx, stm);
        fz_drop_output(ctx, out);
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        pdf_drop_document(ctx, copy);
        fz_rethrow(ctx);
    }
    return copy;
}

// In the copy, set page i+1's CropBox to cropBoxes[i]; skip empty boxes.
// Boxes are in PageMediabox() space. The open document is not changed.
bool EngineMupdfSaveCropped(EngineBase* engine, Str path, const Vec<RectF>& cropBoxes) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    if (!epdf || !epdf->pdfdoc || len(path) == 0) {
        return false;
    }
    auto* ctx = epdf->Ctx();
    ScopedRecursiveMutex scope(&epdf->docLock);
    pdf_document* copy = nullptr;
    pdf_page* page = nullptr;
    bool ok = false;
    fz_var(copy);
    fz_var(page);
    fz_var(ok);
    fz_try(ctx) {
        pdf_write_options opts = gPdfDefaultWriteOptions;
        opts.do_incremental = 0;
        copy = CopyPdfForPageEdit(ctx, epdf->pdfdoc);
        int n = std::min(pdf_count_pages(ctx, copy), len(cropBoxes));
        for (int i = 0; i < n; i++) {
            RectF r = cropBoxes[i];
            if (r.IsEmpty()) {
                continue;
            }
            page = pdf_load_page(ctx, copy, i);
            fz_rect box = {r.x, r.y, r.x + r.dx, r.y + r.dy};
            pdf_set_page_box(ctx, page, FZ_CROP_BOX, box);
            fz_drop_page(ctx, (fz_page*)page);
            page = nullptr;
        }
        opts.do_compress = 1;
        pdf_save_document(ctx, copy, CStrTemp(path), &opts);
        ok = true;
    }
    fz_always(ctx) {
        fz_drop_page(ctx, (fz_page*)page);
        pdf_drop_document(ctx, copy);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        logf("EngineMupdfSaveCropped: saving '%s' failed: '%s'\n", path, Str(fz_caught_message(ctx)));
    }
    return ok;
}

enum class ClipOptimization : u8 {
    Unknown,
    Disabled,
    Enabled,
    InvalidPage
};

static ClipOptimization TryClipOptimization(EngineMupdf* e, int pageNo) {
    if (!e->pagesLock.TryLock()) {
        return ClipOptimization::Unknown;
    }
    defer {
        e->pagesLock.Unlock();
    };
    if (pageNo < 1 || pageNo > e->pageCount) {
        return ClipOptimization::InvalidPage;
    }
    FzPageInfo* pageInfo = e->PageInfoByPageNo(pageNo);
    if (!pageInfo || !pageInfo->page || !pageInfo->fullyLoaded) {
        return ClipOptimization::Unknown;
    }

    fz_rect mbox = ToFzRect(e->PageMediabox(pageNo));
    // check if any image covers at least 90% of the page
    for (auto& img : pageInfo->images) {
        fz_rect ir = img->rect;
        if (FzRectOverlap(mbox, ir) >= 0.9f) {
            return ClipOptimization::Disabled;
        }
    }
    return ClipOptimization::Enabled;
}

bool EngineMupdf::HasClipOptimizations(int pageNo) {
    if (!pdfdoc || pageNo < 1) {
        return false;
    }
    // The UI thread asks on every zoom/scroll (RenderCache::GetTileRes), so never
    // wait for the answer: pagesLock can be held for the length of an image
    // decode by a render thread that is itself queued on renderLock, which
    // stalls the UI mid-mouse-wheel.
    // The answer must not flip-flop, though: it picks the tile resolution, and
    // RenderCache::Paint frees every tile of a page that isn't at the current
    // resolution. Answering "no" only while pagesLock happens to be busy made
    // the visible tiles re-render in a loop at higher zoom (#6154), so fall
    // back to the last answer we got for the page.
    ClipOptimization res = TryClipOptimization(this, pageNo);
    if (res == ClipOptimization::InvalidPage) {
        return false;
    }
    ScopedMutex scope(&clipOptLock);
    if (res != ClipOptimization::Unknown) {
        if (pageNo <= len(clipOptKnown) || VecResize(clipOptKnown, pageNo)) {
            clipOptKnown[pageNo - 1] = (u8)res;
        }
        return res == ClipOptimization::Enabled;
    }
    return pageNo <= len(clipOptKnown) && clipOptKnown[pageNo - 1] == (u8)ClipOptimization::Enabled;
}

TempStr EngineMupdf::GetPageLabelTemp(int pageNo) const {
    if (!pageLabels || pageNo < 1 || pageCount < pageNo) {
        return EngineBase::GetPageLabelTemp(pageNo);
    }

    TempStr res = (*pageLabels)[pageNo - 1];
    if (len(res) == 0 || str::ContainsI(res, StrL(".pdg"))) {
        return EngineBase::GetPageLabelTemp(pageNo);
    }
    return res;
}

int EngineMupdf::GetPageByLabel(Str label) const {
    if (!pdfdoc) {
        // non-pdf documents don't have labels so label is just a page number as string
        return EngineBase::GetPageByLabel(label);
    }
    int pageNo = 0;
    if (pageLabels) {
        pageNo = pageLabels->Find(label) + 1;
    }

    if (!pageNo) {
        return EngineBase::GetPageByLabel(label);
    }

    return pageNo;
}

bool IsEngineMupdfSupportedFileType(FileType kind) {
    return kind == FileType::PDF || kind == FileType::Epub || kind == FileType::Markdown || kind == FileType::Fb2 ||
           kind == FileType::Fb2z || kind == FileType::HTML || kind == FileType::Svg || kind == FileType::Xps ||
           kind == FileType::Txt || kind == FileType::PalmDoc || kind == FileType::Ofd || IsOfficeFileType(kind);
}

EngineBase* CreateEngineMupdfFromFile(Str path, FileType kind, int displayDPI, PasswordUI* pwdUI) {
    if (len(path) == 0) {
        return nullptr;
    }
    if (kind == FileType::Fb2z) {
        AutoDelete archive = OpenArchiveFromFile(path, /*eagerLoad=*/true);
        if (!archive) {
            return {};
        }
        auto files = archive->GetFileInfos();
        if (len(files) != 1) {
            return {};
        }
        auto* fi = archive->GetFileDataById(0);
        if (!fi || !fi->data) {
            return {};
        }
        Str d = Str(fi->data, fi->fileSizeUncompressed);
        EngineMupdf* engine = new EngineMupdf();
        if (displayDPI < 70) {
            displayDPI = 96;
        }
        engine->displayDPI = displayDPI;
        fz_stream* stm = FzStreamFromData(engine->Ctx(), (u8*)d.s, d.len);
        if (!engine->LoadFromStream(stm, StrL("foo.fb2"), pwdUI) || !engine->FinishLoading()) {
            SafeEngineRelease(&engine);
            return {};
        }
        engine->SetFilePath(path);
        return engine;
    }
    EngineMupdf* engine = new EngineMupdf();
    if (displayDPI < 70) {
        displayDPI = 96;
    }
    engine->displayDPI = displayDPI;
    if (!engine->Load(path, pwdUI, kind)) {
        SafeEngineRelease(&engine);
        return nullptr;
    }
    TempStr ext = GetExtForFileTypeTemp(kind);
    if (ext) {
        str::ReplaceWithCopy(&engine->defaultExt, ext);
    }
    return engine;
}

EngineBase* CreateEngineMupdfFromData(Str data, Str nameHint, PasswordUI* pwdUI) {
    EngineMupdf* engine = new EngineMupdf();
    fz_stream* stm = FzStreamFromData(engine->Ctx(), (u8*)data.s, data.len);
    if (!engine->LoadFromStream(stm, nameHint, pwdUI) || !engine->FinishLoading()) {
        SafeEngineRelease(&engine);
        return nullptr;
    }
    return engine;
}

EngineBase* CreateOfficePreview(Str pdf, Str sourcePath) {
    if (len(pdf) == 0) {
        return nullptr;
    }
    auto* engine = new EngineMupdf();
    engine->SetFilePath(sourcePath);
    engine->isOfficePreview = true;
    fz_stream* stream = FzStreamFromData(engine->Ctx(), (const u8*)pdf.s, len(pdf));
    if (!engine->LoadFromStream(stream, StrL("office-preview.pdf"), nullptr) || !engine->pdfdoc ||
        !engine->FinishLoading()) {
        SafeEngineRelease(&engine);
        return nullptr;
    }
    str::ReplaceWithCopy(&engine->defaultExt, path::GetExtTemp(sourcePath));
    return engine;
}

static void AppendLoadedAnnotations(EngineMupdf* e, Vec<Annotation*>& annotsOut) {
    VecClear(annotsOut);
    ForEachPageInfo(e, [&annotsOut](FzPageInfo* pi) {
        if (pi && pi->annotsLoaded) {
            VecAppendVec(annotsOut, pi->annotations);
        }
    });
}

// Collect Annotation* already sitting on FzPageInfo. Does not load pages.
void EngineMupdfGetLoadedAnnotations(EngineBase* engine, Vec<Annotation*>& annotsOut) {
    VecClear(annotsOut);
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc) {
        return;
    }
    ScopedRecursiveMutex scope(&e->pagesLock);
    AppendLoadedAnnotations(e, annotsOut);
}

bool EngineMupdfAnnotsLoadDone(EngineBase* engine) {
    EngineMupdf* e = AsEngineMupdf(engine);
    return e && e->annotLoadDone;
}

// Like EngineMupdfGetLoadedAnnotations but does not wait for pagesLock.
bool EngineMupdfTryGetLoadedAnnotations(EngineBase* engine, Vec<Annotation*>& annotsOut) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc) {
        VecClear(annotsOut);
        return true;
    }
    if (!e->pagesLock.TryLock()) {
        return false;
    }
    AppendLoadedAnnotations(e, annotsOut);
    e->pagesLock.Unlock();
    return true;
}

// Load each page just far enough to read its annots (not stext/links). Callers
// that need the complete list now (tests, matching after reload) use this.
bool EngineGetAnnotations(EngineBase* engine, Vec<Annotation*>& annotsOut) {
    VecClear(annotsOut);
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e) {
        return false;
    }
    if (!e->pdfdoc) {
        return true;
    }
    for (int i = 1; i <= e->pageCount; i++) {
        FzPageInfo* pi = e->GetFzPageInfo(i, true);
        if (!pi) {
            continue;
        }
        VecAppendVec(annotsOut, pi->annotations);
    }
    return true;
}

static void AnnotLoadFinished(EngineMupdf* e) {
    e->annotLoadDone = true;
    Func0 cb = e->annotLoadDoneCb;
    if (!AtomicIntGet(&e->annotLoadCancel)) {
        cb.Call();
    }
    AtomicIntDec(&gDangerousThreadCount);
    e->Release();
}

static void AnnotLoadProgressUi(EngineMupdf* e) {
    Func0 cb = e->annotLoadDoneCb;
    if (!AtomicIntGet(&e->annotLoadCancel) && cb.IsValid()) {
        cb.Call();
    }
    e->Release();
}

static void PostAnnotLoadProgress(EngineMupdf* e) {
    if (AtomicIntGet(&e->annotLoadCancel)) {
        return;
    }
    if (!e->annotLoadDoneCb.IsValid()) {
        return;
    }
    e->AddRef();
    auto fn = MkFunc0(AnnotLoadProgressUi, e);
    uitask::Post(fn, "AnnotLoadProgress");
}

static int CountLoadedAnnots(EngineMupdf* e) {
    int n = 0;
    ScopedRecursiveMutex scope(&e->pagesLock);
    ForEachPageInfo(e, [&n](FzPageInfo* pi) {
        if (pi && pi->annotsLoaded) {
            n += len(pi->annotations);
        }
    });
    return n;
}

static int LoadAnnotsForPageNo(EngineMupdf* e, int pageNo) {
    if (pageNo < 1 || pageNo > e->pageCount) {
        return 0;
    }
    int before = 0;
    {
        ScopedRecursiveMutex scope(&e->pagesLock);
        FzPageInfo* pi = e->PageInfoByPageNo(pageNo);
        if (pi && pi->annotsLoaded) {
            return 0;
        }
        if (pi) {
            before = len(pi->annotations);
        }
    }
    FzPageInfo* pi = e->GetFzPageInfo(pageNo, true);
    if (!pi) {
        return 0;
    }
    int after = len(pi->annotations);
    if (after < before) {
        return 0;
    }
    return after - before;
}

static void AnnotLoadThread(EngineMupdf* e) {
    Vec<int> first = e->annotLoadFirstPages;
    int nPages = e->pageCount;
    int nSincePost = 0;
    bool postedAny = false;
    TimeStamp lastPost = TimeGet();

    auto maybePost = [&](bool force) {
        if (AtomicIntGet(&e->annotLoadCancel)) {
            return;
        }
        if (!force && nSincePost < 16) {
            return;
        }
        if (!force && postedAny && TimeSinceInMs(lastPost) < 1000) {
            return;
        }
        if (!force && nSincePost < 1) {
            return;
        }
        if (force && CountLoadedAnnots(e) == 0 && nSincePost == 0) {
            return;
        }
        logf("AnnotLoadProgress: force=%d nSincePost=%d loaded=%d\n", (int)force, nSincePost, CountLoadedAnnots(e));
        PostAnnotLoadProgress(e);
        nSincePost = 0;
        lastPost = TimeGet();
        postedAny = true;
    };

    for (int pageNo : first) {
        if (AtomicIntGet(&e->annotLoadCancel)) {
            break;
        }
        nSincePost += LoadAnnotsForPageNo(e, pageNo);
    }
    // Current / visible pages: show them immediately, even if fewer than 16.
    maybePost(true);

    for (int i = 1; i <= nPages; i++) {
        if (AtomicIntGet(&e->annotLoadCancel)) {
            break;
        }
        nSincePost += LoadAnnotsForPageNo(e, i);
        maybePost(false);
    }
    e->ReleaseTextExtractionThreadContext();
    if (AtomicIntGet(&e->annotLoadCancel)) {
        AtomicIntDec(&gDangerousThreadCount);
        e->Release();
        return;
    }
    auto fn = MkFunc0(AnnotLoadFinished, e);
    uitask::Post(fn, "AnnotLoadFinished");
}

// Loads one page's annotation wrappers (page + annot dicts, not stext).
void EngineMupdfLoadAnnotsForPage(EngineBase* engine, int pageNo) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || pageNo < 1 || pageNo > e->pageCount) {
        return;
    }
    FzPageInfo* pi = e->GetFzPageInfo(pageNo, true);
    if (!pi) {
        logf("EngineMupdfLoadAnnotsForPage: page %d failed\n", pageNo);
    }
}

// the annotations of one page, loading them if needed
void EngineMupdfGetPageAnnotations(EngineBase* engine, int pageNo, Vec<Annotation*>& annotsOut) {
    VecClear(annotsOut);
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc || pageNo < 1 || pageNo > e->pageCount) {
        return;
    }
    FzPageInfo* pi = e->GetFzPageInfo(pageNo, true);
    if (pi) {
        ScopedRecursiveMutex scope(&e->pagesLock);
        VecAppendVec(annotsOut, pi->annotations);
    }
}

void EngineMupdfStartLoadAllAnnotations(EngineBase* engine, const Vec<int>& firstPages, const Func0& onProgress) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc) {
        return;
    }
    // a running load thread reads annotLoadDoneCb, so set it only before it starts
    if (e->annotLoadDone || e->annotLoadStarted) {
        return;
    }
    e->annotLoadDoneCb = onProgress;
    bool allLoaded = true;
    {
        // PDF is always single-chapter (annotations are PDF-only)
        ScopedRecursiveMutex scope(&e->pagesLock);
        for (FzPageInfo* pi : *e->chapterPages[0]) {
            if (!pi || !pi->annotsLoaded) {
                allLoaded = false;
                break;
            }
        }
    }
    if (allLoaded) {
        e->annotLoadStarted = true;
        e->annotLoadDone = true;
        return;
    }
    e->annotLoadFirstPages = firstPages;
    e->annotLoadStarted = true;
    e->AddRef();
    AtomicIntInc(&gDangerousThreadCount);
    auto fn = MkFunc0(AnnotLoadThread, e);
    ThreadHandle th = StartThread(fn, StrL("LoadAnnots"));
    if (!th) {
        AtomicIntDec(&gDangerousThreadCount);
        e->Release();
        e->annotLoadDone = true;
        onProgress.Call();
        return;
    }
    SafeCloseThreadHandle(&th);
}

bool EngineHasUnsavedAnnotations(EngineBase* engine) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    return epdf && epdf->pdfdoc && !epdf->isOfficePreview && epdf->modifiedAnnotations;
}

// redaction marks the user made in this session. Marks that came with the
// file don't count: they surface only as their page gets loaded, so the button
// would appear out of nowhere when an annotation is selected
bool EngineHasUserRedactMarks(EngineBase* engine) {
    EngineMupdf* e = AsEngineMupdf(engine);
    return e && e->createdRedactMark && EngineHasRedactMarks(engine);
}

static bool HasRedactAnnot(const Vec<Annotation*>& annots) {
    for (Annotation* a : annots) {
        if (a && a->type == AnnotationType::Redact) {
            return true;
        }
    }
    return false;
}

bool EngineHasRedactMarks(EngineBase* engine) {
    Vec<Annotation*> annots;
    EngineMupdfGetLoadedAnnotations(engine, annots);
    return HasRedactAnnot(annots);
}

// For menu and toolbar state, which is rebuilt on every page change: a render
// holds pagesLock for as long as the page takes, and waiting for it froze
// navigation (#6362). While it is held, answers what it last saw.
bool EngineHasRedactMarksNoWait(EngineBase* engine) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e) {
        return false;
    }
    Vec<Annotation*> annots;
    if (EngineMupdfTryGetLoadedAnnotations(engine, annots)) {
        e->hasRedactMarksSeen = HasRedactAnnot(annots);
    }
    return e->hasRedactMarksSeen;
}

static void DropPageImages(fz_context* ctx, FzPageInfo* pi) {
    for (FitzPageImageInfo* img : pi->images) {
        if (img && img->image) {
            fz_drop_image(ctx, img->image);
            img->image = nullptr;
        }
    }
    DeleteVecMembers(pi->images);
}

// Drop cached page bits that were built from the old content stream.
// Caller holds pagesLock and renderLock. Leaves annotation wrappers in place.
static void InvalidateFzPageAfterContentChange(const PageRenderScope& scope, FzPageInfo* pi) {
    EngineMupdf* e = scope.GetEngine();
    if (!e) {
        return;
    }
    auto* ctx = e->Ctx();
    if (pi->displayList) {
        fz_drop_display_list(ctx, pi->displayList);
        pi->displayList = nullptr;
    }
    pi->ResetDarkMode();
    pi->contentImagesCollected = false;
    DropPageImages(ctx, pi);
    DeleteVecMembers(pi->links);
    DeleteVecMembers(pi->autoLinks);
    AtomicIntInc(&e->elementsGeneration);
    if (pi->retainedLinks) {
        fz_drop_link(ctx, pi->retainedLinks);
        pi->retainedLinks = nullptr;
    }
    pi->elementsNeedRebuilding = true;
    pi->fullyLoaded = false;
}

// Apply every /Redact annotation: rewrite the page content, drop the marks,
// and return the Sumatra wrappers that MuPDF deleted (caller must Detach +
// DeleteAnnotation). Incremental save is unsafe afterwards; pdfdoc->redacted
// already forces a full rewrite in EngineMupdfSaveUpdated.
bool EngineMupdfApplyRedactions(EngineBase* engine, Vec<Annotation*>& deletedOut) {
    VecReset(deletedOut);
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc) {
        return false;
    }

    pdf_redact_options opts{};
    opts.black_boxes = 1;
    opts.image_method = PDF_REDACT_IMAGE_PIXELS;
    opts.line_art = PDF_REDACT_LINE_ART_REMOVE_IF_TOUCHED;
    opts.text = PDF_REDACT_TEXT_REMOVE;

    auto* ctx = e->Ctx();
    bool any = false;
    // MuPDF journals each page separately; applying is one undo step.
    ScopedEngineOperation op(engine, "Apply redactions");
    PageRenderScope scope(e);

    for (int pageNo = 1; pageNo <= e->pageCount; pageNo++) {
        FzPageInfo* pi = GetFzPageInfoLocked(scope, e->LocationFromPageNo(pageNo), true, nullptr);
        if (!pi || !pi->page) {
            continue;
        }

        bool hasRedact = false;
        for (Annotation* a : pi->annotations) {
            if (a && a->type == AnnotationType::Redact) {
                hasRedact = true;
                break;
            }
        }
        if (!hasRedact) {
            continue;
        }

        Vec<Annotation*> before = pi->annotations;
        int did = 0;
        bool failed = false;
        {
            ScopedRecursiveMutex docScope(&e->docLock);
            fz_try(ctx) {
                pdf_page* page = pdf_page_from_fz_page(ctx, pi->page);
                if (page) {
                    did = pdf_redact_page(ctx, e->pdfdoc, page, &opts);
                }
            }
            fz_catch(ctx) {
                fz_report_error(ctx);
                failed = true;
                logf("EngineMupdfApplyRedactions: pdf_redact_page failed on page %d\n", pageNo);
            }
        }
        if (failed || !did) {
            continue;
        }

        Vec<pdf_annot*> live;
        bool listedLive = false;
        {
            ScopedRecursiveMutex docScope(&e->docLock);
            fz_try(ctx) {
                pdf_page* page = pdf_page_from_fz_page(ctx, pi->page);
                for (pdf_annot* a = page ? pdf_first_annot(ctx, page) : nullptr; a; a = pdf_next_annot(ctx, a)) {
                    VecAppend(live, a);
                }
                listedLive = true;
            }
            fz_catch(ctx) {
                fz_report_error(ctx);
            }
        }

        for (Annotation* w : before) {
            if (!w) {
                continue;
            }
            bool gone = listedLive ? VecFind(live, w->pdfannot) < 0 : w->type == AnnotationType::Redact;
            if (!gone) {
                continue;
            }
            w->pdfannot = nullptr;
            VecRemove(pi->annotations, w);
            VecAppend(deletedOut, w);
        }

        {
            ScopedRecursiveMutex docScope(&e->docLock);
            RebuildCommentsFromAnnotations(ctx, pi);
        }
        InvalidateFzPageAfterContentChange(scope, pi);
        e->InvalidateTextForPage(pageNo);
        any = true;
    }

    if (any) {
        e->modifiedAnnotations = true;
        // the marks are burned in and gone; nothing left to apply
        e->createdRedactMark = false;
    }
    return any;
}

//--- replacing an image embedded in a PDF

// The image imageIdx of a page (as PageElementImage::imageID counts them) as a
// PNG file, for editing it in another app. Caller owns the result.
Str EngineMupdfImageAsPng(EngineBase* engine, int pageNo, int imageIdx) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e) {
        return {};
    }
    FzPageInfo* pi = e->GetFzPageInfo(pageNo, false);
    if (!pi || !pi->page) {
        return {};
    }
    auto* ctx = e->Ctx();
    ScopedMutex renderScope(&e->renderLock);
    ScopedRecursiveMutex scope(&e->docLock);
    fz_image* image = FzFindImageAtIdx(ctx, pi, imageIdx);
    if (!image) {
        return {};
    }
    Str res;
    fz_buffer* buf = nullptr;
    fz_var(buf);
    fz_try(ctx) {
        buf = fz_new_buffer_from_image_as_png(ctx, image, fz_default_color_params);
        unsigned char* data = nullptr;
        size_t n = fz_buffer_storage(ctx, buf, &data);
        if (data && n > 0 && n <= (size_t)INT_MAX) {
            res = str::Dup(Str((char*)data, (int)n));
        }
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, buf);
        fz_drop_image(ctx, image);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return res;
}

// a and b decode the same: when the image store dropped the one the page shows,
// loading the XObject again gives a new fz_image for the same stream
static bool SameImageData(fz_context* ctx, fz_image* a, fz_image* b) {
    if (a->w != b->w || a->h != b->h || a->bpc != b->bpc || a->n != b->n) {
        return false;
    }
    fz_compressed_buffer* ca = fz_compressed_image_buffer(ctx, a);
    fz_compressed_buffer* cb = fz_compressed_image_buffer(ctx, b);
    if (!ca || !cb || !ca->buffer || !cb->buffer) {
        return false;
    }
    unsigned char* da = nullptr;
    unsigned char* db = nullptr;
    size_t na = fz_buffer_storage(ctx, ca->buffer, &da);
    size_t nb = fz_buffer_storage(ctx, cb->buffer, &db);
    return na == nb && na > 0 && memcmp(da, db, na) == 0;
}

// how deep form XObjects (which have resources of their own) are searched
constexpr int kMaxFormDepth = 6;

// The XObject dictionary entry that draws image, searched in res and the
// resources of the forms it uses. Must be called inside fz_try.
static bool FindImageXObject(fz_context* ctx, pdf_document* doc, pdf_obj* res, fz_image* image, int depth,
                             pdf_obj** dictOut, pdf_obj** keyOut) {
    pdf_obj* xobjs = pdf_dict_get(ctx, res, PDF_NAME(XObject));
    int n = pdf_dict_len(ctx, xobjs);
    for (int i = 0; i < n; i++) {
        pdf_obj* val = pdf_dict_get_val(ctx, xobjs, i);
        pdf_obj* subtype = pdf_dict_get(ctx, val, PDF_NAME(Subtype));
        if (pdf_name_eq(ctx, subtype, PDF_NAME(Image))) {
            fz_image* candidate = pdf_load_image(ctx, doc, val);
            bool same = candidate == image || SameImageData(ctx, candidate, image);
            fz_drop_image(ctx, candidate);
            if (same) {
                *dictOut = xobjs;
                *keyOut = pdf_dict_get_key(ctx, xobjs, i);
                return true;
            }
            continue;
        }
        if (depth < kMaxFormDepth && pdf_name_eq(ctx, subtype, PDF_NAME(Form))) {
            pdf_obj* formRes = pdf_dict_get(ctx, val, PDF_NAME(Resources));
            if (formRes && FindImageXObject(ctx, doc, formRes, image, depth + 1, dictOut, keyOut)) {
                return true;
            }
        }
    }
    return false;
}

// Draws imageData (a PNG, JPEG, ... file) where the page's image imageIdx was,
// in the same place and size. Only this page's resources change: another page
// using the same image keeps it. One undo step. False for an inline image or
// one that couldn't be found.
bool EngineMupdfReplaceImage(EngineBase* engine, int pageNo, int imageIdx, Str imageData) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc || len(imageData) == 0) {
        return false;
    }
    auto* ctx = e->Ctx();
    ScopedEngineOperation op(engine, "Replace image");
    PageRenderScope scope(e);
    FzPageInfo* pi = GetFzPageInfoLocked(scope, e->LocationFromPageNo(pageNo), true, nullptr);
    if (!pi || !pi->page) {
        return false;
    }

    bool ok = false;
    {
        ScopedRecursiveMutex docScope(&e->docLock);
        fz_image* old = FzFindImageAtIdx(ctx, pi, imageIdx);
        if (!old) {
            return false;
        }
        fz_buffer* buf = nullptr;
        fz_image* img = nullptr;
        pdf_obj* ref = nullptr;
        fz_var(buf);
        fz_var(img);
        fz_var(ref);
        fz_try(ctx) {
            pdf_page* page = pdf_page_from_fz_page(ctx, pi->page);
            pdf_obj* res = page ? pdf_dict_get_inheritable(ctx, page->obj, PDF_NAME(Resources)) : nullptr;
            pdf_obj* dict = nullptr;
            pdf_obj* key = nullptr;
            if (res && FindImageXObject(ctx, e->pdfdoc, res, old, 0, &dict, &key)) {
                buf = fz_new_buffer_from_copied_data(ctx, (const unsigned char*)imageData.s, (size_t)len(imageData));
                img = fz_new_image_from_buffer(ctx, buf);
                ref = pdf_add_image(ctx, e->pdfdoc, img);
                pdf_dict_put(ctx, dict, key, ref);
                ok = true;
            }
        }
        fz_always(ctx) {
            pdf_drop_obj(ctx, ref);
            fz_drop_image(ctx, img);
            fz_drop_buffer(ctx, buf);
            fz_drop_image(ctx, old);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            ok = false;
        }
    }
    if (!ok) {
        logf("EngineMupdfReplaceImage: image %d on page %d not replaced\n", imageIdx, pageNo);
        return false;
    }
    InvalidateFzPageAfterContentChange(scope, pi);
    e->InvalidateTextForPage(pageNo);
    e->modifiedAnnotations = true;
    StartLoadingFileBytes(e);
    return true;
}

// Runs fn on the page's pdf_page with the engine's page, render and document
// locks held (see PdfContentEdit.cpp). With undoName the call is an edit: it is
// one undo step, and when fn returns true (it didn't throw) what the engine
// cached about the page's content is dropped and the document counts as
// changed. Without it, fn only reads.
bool EngineMupdfWithPdfPage(EngineBase* engine, int pageNo, const char* undoName, EnginePdfPageFn fn, void* arg) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc || !fn || pageNo < 1 || pageNo > engine->PageCount()) {
        return false;
    }
    auto* ctx = e->Ctx();
    bool isEdit = undoName != nullptr;
    if (isEdit) {
        EngineMupdfBeginOperation(engine, undoName);
    }
    bool ok = false;
    {
        PageRenderScope scope(e);
        FzPageInfo* pi = GetFzPageInfoLocked(scope, e->LocationFromPageNo(pageNo), true, nullptr);
        if (pi && pi->page) {
            ScopedRecursiveMutex docScope(&e->docLock);
            fz_var(ok);
            fz_try(ctx) {
                pdf_page* page = pdf_page_from_fz_page(ctx, pi->page);
                ok = page && fn(ctx, page, arg);
            }
            fz_catch(ctx) {
                fz_report_error(ctx);
                ok = false;
            }
            if (ok && isEdit) {
                InvalidateFzPageAfterContentChange(scope, pi);
            }
        }
    }
    if (isEdit) {
        EngineMupdfEndOperation(engine);
        if (ok) {
            e->InvalidateTextForPage(pageNo);
            e->modifiedAnnotations = true;
            StartLoadingFileBytes(e);
        }
    }
    return ok;
}

//--- Undo / redo, on top of MuPDF's journal (see pdf_enable_journal)

// Where we are in the undo history: 0 is the document as it was loaded,
// *stepsOut is the number of recorded steps. -1 if the document isn't
// journalled or MuPDF refused to answer (it does while an operation is open).
int EngineMupdfUndoPos(EngineMupdf* e, int* stepsOut) {
    if (stepsOut) {
        *stepsOut = 0;
    }
    if (!e || !e->pdfdoc || e->journalNesting > 0) {
        return -1;
    }
    auto* ctx = e->Ctx();
    ScopedRecursiveMutex docScope(&e->docLock);
    int steps = 0;
    int pos = -1;
    fz_try(ctx) {
        pos = pdf_undoredo_state(ctx, e->pdfdoc, &steps);
    }
    fz_catch(ctx) {
        // MuPDF throws while an edit/appearance op is still open (e.g. selecting
        // a file attachment rebuilds its property row, then the toolbar asks
        // undo/redo). That is expected; do not log it as an error.
        if (fz_caught(ctx) != FZ_ERROR_ARGUMENT) {
            fz_report_error(ctx);
        } else {
            fz_ignore_error(ctx);
        }
        pos = -1;
    }
    if (stepsOut && pos >= 0) {
        *stepsOut = steps;
    }
    return pos;
}

// One operation is one undo step. MuPDF's annotation setters open one
// themselves, so this is for grouping a whole gesture (create, paste, a resize
// drag that writes on every mouse move) into a single step. Nested operations
// fold into the outermost one. Must be paired with EngineMupdfEndOperation().
void EngineMupdfBeginOperation(EngineBase* engine, const char* name) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc) {
        return;
    }
    auto* ctx = e->Ctx();
    ScopedRecursiveMutex docScope(&e->docLock);
    fz_try(ctx) {
        pdf_begin_operation(ctx, e->pdfdoc, name);
        e->journalNesting++;
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
}

void EngineMupdfEndOperation(EngineBase* engine) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc || e->journalNesting <= 0) {
        return;
    }
    auto* ctx = e->Ctx();
    ScopedRecursiveMutex docScope(&e->docLock);
    fz_try(ctx) {
        pdf_end_operation(ctx, e->pdfdoc);
        e->journalNesting--;
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        e->journalNesting--;
    }
}

// NoWait is for menu and toolbar state, rebuilt on every page change: a render
// holds docLock for as long as the page takes to draw (#6362). While it is
// held, answers what it last saw.
static int UndoPosNoWait(EngineMupdf* e, int* stepsOut) {
    if (!e) {
        *stepsOut = 0;
        return -1;
    }
    if (e->docLock.TryLock()) {
        e->undoPosSeen = EngineMupdfUndoPos(e, &e->undoStepsSeen);
        e->docLock.Unlock();
    }
    *stepsOut = e->undoStepsSeen;
    return e->undoPosSeen;
}

bool EngineCanUndoRedo(EngineBase* engine, UndoDir dir, EngineWait wait) {
    EngineMupdf* e = AsEngineMupdf(engine);
    int steps = 0;
    int pos = wait == EngineWait::Wait ? EngineMupdfUndoPos(e, &steps) : UndoPosNoWait(e, &steps);
    if (dir == UndoDir::Undo) {
        return pos > 0;
    }
    return pos >= 0 && pos < steps;
}

static Annotation* FindWrapperForPdfAnnot(const Vec<Annotation*>& annots, pdf_annot* a) {
    for (Annotation* w : annots) {
        if (w && w->pdfannot == a) {
            return w;
        }
    }
    return nullptr;
}

// Rebuild `wrappers` so it matches `live`, in page order: keep the wrapper of
// an annotation that is still there, make one for an annotation that (re)appeared
// and hand back the ones whose pdf_annot MuPDF freed.
// A wrapper we keep across an undo / redo caches the bounds the annotation had
// before the step, and the step may well have been a resize or a move. Nothing
// else the wrapper holds can change under it: an annotation that went away is
// dropped, one that came back gets a fresh wrapper.
static void RefreshWrapperBounds(EngineMupdf* e, Annotation* w) {
    if (!w || !w->pdfannot) {
        return;
    }
    fz_context* ctx = e->Ctx();
    ScopedRecursiveMutex docScope(&e->docLock);
    fz_rect bounds = {};
    fz_try(ctx) {
        bounds = pdf_bound_annot(ctx, w->pdfannot);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return;
    }
    w->bounds = ToRectF(bounds);
}

static void ResyncWrapperList(EngineMupdf* e, int pageNo, Vec<Annotation*>& wrappers, const Vec<pdf_annot*>& live,
                              Vec<Annotation*>& removedOut) {
    Vec<Annotation*> res;
    for (pdf_annot* a : live) {
        Annotation* w = FindWrapperForPdfAnnot(wrappers, a);
        if (!w) {
            w = MakeAnnotationWrapper(e, a, pageNo);
            if (!w) {
                continue;
            }
        } else {
            RefreshWrapperBounds(e, w);
        }
        VecAppend(res, w);
    }
    for (Annotation* w : wrappers) {
        if (!w || VecContains(res, w)) {
            continue;
        }
        // its pdf_annot is gone; the wrapper must not reach MuPDF again
        w->pdfannot = nullptr;
        VecAppend(removedOut, w);
    }
    wrappers = res;
}

//--- inserting pages
//
// MuPDF renumbers its open pages when the page tree changes (pdf_insert_page,
// undo, redo). Our page table, indexed by page number, is rebuilt to match:
// each entry follows its PDF page object, keeping what was loaded for it.

// the PDF object number of every page, in order. False if the page tree can't
// be read
static bool GetPageObjNums(EngineMupdf* e, Vec<int>& out) {
    VecReset(out);
    auto* ctx = e->Ctx();
    ScopedRecursiveMutex docScope(&e->docLock);
    bool ok = false;
    fz_var(ok);
    fz_try(ctx) {
        int n = pdf_count_pages(ctx, e->pdfdoc);
        for (int i = 0; i < n; i++) {
            VecAppend(out, pdf_to_num(ctx, pdf_lookup_page_obj(ctx, e->pdfdoc, i)));
        }
        ok = true;
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return ok;
}

// the entry of v for page object num, the one nearest to at; -1 if none
static int FindPageEntry(const Vec<FzPageInfo*>& v, const Vec<u8>& taken, int num, int at) {
    int n = len(v);
    for (int d = 0; d < n + at; d++) {
        int below = at - d;
        if (below >= 0 && below < n && !taken[below] && v[below]->objNum == num) {
            return below;
        }
        int above = at + d;
        if (d > 0 && above < n && !taken[above] && v[above]->objNum == num) {
            return above;
        }
    }
    return -1;
}

// newPageNo[old page number] is its new number, 0 for a page that is gone
static int MovedPageNo(const Vec<int>& newPageNo, int pageNo) {
    if (pageNo < 1 || pageNo >= len(newPageNo)) {
        return pageNo;
    }
    int moved = newPageNo[pageNo];
    // pointing at a removed page: the one that took its place, or the last
    return moved > 0 ? moved : std::min(pageNo, len(newPageNo) - 1);
}

static void MoveTocPages(TocItem* item, const Vec<int>& newPageNo, int nPages) {
    for (; item; item = item->next) {
        if (item->pageNo > 0) {
            item->pageNo = std::min(MovedPageNo(newPageNo, item->pageNo), nPages);
            item->loc = {};
        }
        IPageDestination* dest = item->dest;
        if (dest && dest->pageNo > 0) {
            dest->pageNo = std::min(MovedPageNo(newPageNo, dest->pageNo), nPages);
            dest->loc = {};
        }
        MoveTocPages(item->child, newPageNo, nPages);
    }
}

// fz_location pages are 0-based
static void MoveOutlinePages(fz_outline* item, const Vec<int>& newPageNo, int nPages) {
    for (; item; item = item->next) {
        if (item->page.page >= 0) {
            item->page.page = std::min(MovedPageNo(newPageNo, item->page.page + 1), nPages) - 1;
        }
        MoveOutlinePages(item->down, newPageNo, nPages);
    }
}

// Rebuilds the page table after pages were inserted or removed. Annotations of
// removed pages go to removedOut, the pages whose /Rotate changed to rotatedOut.
// False if the pages are as they were (rotatedOut is then not filled in)
static bool SyncPageTable(const PageRenderScope& scope, Vec<Annotation*>& removedOut, Vec<int>& rotatedOut) {
    EngineMupdf* e = scope.GetEngine();
    Vec<int> nums;
    if (!GetPageObjNums(e, nums) || len(nums) == 0) {
        return false;
    }
    Vec<FzPageInfo*>* old = e->chapterPages[0];
    int n = len(nums);
    int nOld = len(*old);
    bool same = n == nOld;
    for (int i = 0; same && i < n; i++) {
        same = nums[i] == (*old)[i]->objNum;
    }
    if (same) {
        return false;
    }

    auto* pages = New<Vec<FzPageInfo*>>(e->arena);
    Vec<u8> taken;
    VecAppendBlanks(taken, nOld);
    Vec<int> newPageNo;
    VecAppendBlanks(newPageNo, nOld + 1);
    for (int i = 0; i < n; i++) {
        int j = FindPageEntry(*old, taken, nums[i], i);
        FzPageInfo* pi = j >= 0 ? (*old)[j] : New<FzPageInfo>(e->arena);
        if (j >= 0) {
            taken[j] = 1;
            newPageNo[j + 1] = i + 1;
        }
        pi->objNum = nums[i];
        VecAppend(*pages, pi);
    }

    // text is cached by page number
    for (int pageNo = 1; pageNo <= nOld; pageNo++) {
        e->InvalidateTextForPage(pageNo);
    }
    auto* ctx = e->Ctx();
    for (int j = 0; j < nOld; j++) {
        if (taken[j]) {
            continue;
        }
        FzPageInfo* pi = (*old)[j];
        for (Vec<Annotation*>* wrappers : {&pi->annotations, &pi->widgets}) {
            for (Annotation* w : *wrappers) {
                // its page is gone: the wrapper must not reach MuPDF again
                w->pdfannot = nullptr;
                VecAppend(removedOut, w);
            }
            VecReset(*wrappers);
        }
        FreePageInfo(ctx, pi);
        pi->~FzPageInfo();
    }
    for (int i = 0; i < n; i++) {
        FzPageInfo* pi = (*pages)[i];
        pi->pageNo = i + 1;
        pi->loc = {1, i + 1};
        for (Annotation* w : pi->annotations) {
            w->pageNo = i + 1;
        }
        for (Annotation* w : pi->widgets) {
            w->pageNo = i + 1;
        }
    }

    // PageMediabox() takes no lock: never let the count exceed the table it reads
    e->pageCount = std::min(e->pageCount, n);
    e->chapterPages[0] = pages;
    e->pageCount = n;
    VecAppend(e->retiredPages, old);
    // brings the chapter table, which PageCount() answers from, in line
    e->PageCount();
    for (int pageNo = 1; pageNo <= n; pageNo++) {
        e->InvalidateTextForPage(pageNo);
    }
    {
        ScopedRecursiveMutex docScope(&e->docLock);
        LoadPdfPageMediaboxes(e, docScope, &rotatedOut);
        LoadPdfPageLabels(e, docScope);
        MoveOutlinePages(e->outline, newPageNo, n);
        if (e->tocTree) {
            MoveTocPages(e->tocTree->root, newPageNo, n);
        }
    }
    logf("SyncPageTable: %d pages, was %d\n", n, nOld);
    return true;
}

// Before the first change to the page tree: which object each page is
static bool RecordPageObjNums(const PageRenderScope& scope) {
    EngineMupdf* e = scope.GetEngine();
    if (e->pageTreeEdited) {
        return true;
    }
    Vec<int> nums;
    Vec<FzPageInfo*>* pages = e->chapterPages[0];
    if (!GetPageObjNums(e, nums) || len(nums) != len(*pages)) {
        return false;
    }
    for (int i = 0; i < len(nums); i++) {
        (*pages)[i]->objNum = nums[i];
    }
    e->pageTreeEdited = true;
    return true;
}

// A rotated page is laid out anew: what was loaded for it (display list, text,
// links, annotation bounds) is in its old orientation. Its annotations go to
// removedOut and come back fresh when the page loads again
static void ReleaseRotatedPage(EngineMupdf* e, int pageNo, Vec<Annotation*>& removedOut) {
    Vec<FzPageInfo*>* pages = e->chapterPages[0];
    if (pageNo < 1 || pageNo > len(*pages)) {
        return;
    }
    FzPageInfo* pi = (*pages)[pageNo - 1];
    for (Vec<Annotation*>* wrappers : {&pi->annotations, &pi->widgets}) {
        for (Annotation* w : *wrappers) {
            w->pdfannot = nullptr;
            VecAppend(removedOut, w);
        }
        VecReset(*wrappers);
    }
    FreePageInfo(e->Ctx(), pi);
    e->InvalidateTextForPage(pageNo);
}

// After the pages were inserted, removed or rotated (or an undo / redo of that):
// bring the page table, sizes and loaded pages in line with the document
static void SyncPageGeometry(const PageRenderScope& scope, Vec<Annotation*>& removedOut) {
    EngineMupdf* e = scope.GetEngine();
    Vec<int> rotated;
    if (!SyncPageTable(scope, removedOut, rotated)) {
        ScopedRecursiveMutex docScope(&e->docLock);
        LoadPdfPageMediaboxes(e, docScope, &rotated);
    }
    for (int pageNo : rotated) {
        ReleaseRotatedPage(e, pageNo, removedOut);
    }
    if (len(rotated) > 0) {
        logf("SyncPageGeometry: %d pages rotated\n", len(rotated));
    }
}

static void SyncPagesAfterUndoRedo(EngineMupdf* e, Vec<Annotation*>& removedOut);

bool EngineMupdfPageTreeEdited(EngineBase* engine) {
    EngineMupdf* e = AsEngineMupdf(engine);
    return e && e->pageTreeEdited;
}

// Puts a blank page after page afterPage (0: before the first), as big as that
// page shows. One undo step. The caller must stop renders and searches first:
// page numbers move
bool EngineMupdfInsertBlankPage(EngineBase* engine, int afterPage) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc || e->HasChapters() || afterPage < 0 || afterPage > e->pageCount) {
        return false;
    }
    auto* ctx = e->Ctx();
    {
        PageRenderScope scope(e);
        if (!RecordPageObjNums(scope)) {
            return false;
        }
    }
    bool ok = false;
    {
        ScopedRecursiveMutex docScope(&e->docLock);
        pdf_obj* resources = nullptr;
        pdf_obj* page = nullptr;
        fz_buffer* contents = nullptr;
        fz_var(resources);
        fz_var(page);
        fz_var(contents);
        fz_var(ok);
        fz_try(ctx) {
            int sizeOf = std::max(afterPage, 1) - 1;
            fz_rect view{};
            fz_matrix ctm{};
            pdf_page_obj_transform(ctx, pdf_lookup_page_obj(ctx, e->pdfdoc, sizeOf), &view, &ctm);
            fz_rect shown = fz_transform_rect(view, ctm);
            fz_rect box = fz_make_rect(0, 0, shown.x1 - shown.x0, shown.y1 - shown.y0);
            resources = pdf_new_dict(ctx, e->pdfdoc, 1);
            contents = fz_new_buffer(ctx, 1);
            pdf_begin_operation(ctx, e->pdfdoc, "Insert blank page");
            fz_try(ctx) {
                page = pdf_add_page(ctx, e->pdfdoc, box, 0, resources, contents);
                pdf_insert_page(ctx, e->pdfdoc, afterPage, page);
                pdf_end_operation(ctx, e->pdfdoc);
            }
            fz_catch(ctx) {
                pdf_abandon_operation(ctx, e->pdfdoc);
                fz_rethrow(ctx);
            }
            ok = true;
        }
        fz_always(ctx) {
            pdf_drop_obj(ctx, page);
            pdf_drop_obj(ctx, resources);
            fz_drop_buffer(ctx, contents);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            logf("EngineMupdfInsertBlankPage: failed after page %d\n", afterPage);
        }
    }
    if (!ok) {
        return false;
    }
    // no annotation goes away
    Vec<Annotation*> removed;
    SyncPagesAfterUndoRedo(e, removed);
    e->modifiedAnnotations = true;
    StartLoadingFileBytes(e);
    return true;
}

// Puts every page of the PDF at path after page afterPage (0: before the
// first). One undo step. Returns how many pages went in, 0 if none did; a
// password-protected PDF sets *needsPassword. The caller must stop renders and
// searches first: page numbers move
int EngineMupdfInsertPdfPages(EngineBase* engine, int afterPage, Str path, bool* needsPassword) {
    if (needsPassword) {
        *needsPassword = false;
    }
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc || e->HasChapters() || afterPage < 0 || afterPage > e->pageCount || len(path) == 0) {
        return 0;
    }
    auto* ctx = e->Ctx();
    {
        PageRenderScope scope(e);
        if (!RecordPageObjNums(scope)) {
            return 0;
        }
    }
    int inserted = 0;
    bool locked = false;
    {
        ScopedRecursiveMutex docScope(&e->docLock);
        TempStr pathZ = str::DupTemp(path);
        pdf_document* src = nullptr;
        pdf_graft_map* map = nullptr;
        fz_var(src);
        fz_var(map);
        fz_var(inserted);
        fz_var(locked);
        fz_try(ctx) {
            src = pdf_open_document(ctx, pathZ.s);
            if (pdf_needs_password(ctx, src) && !pdf_authenticate_password(ctx, src, "")) {
                locked = true;
                fz_throw(ctx, FZ_ERROR_ARGUMENT, "password needed");
            }
            int n = pdf_count_pages(ctx, src);
            map = pdf_new_graft_map(ctx, e->pdfdoc);
            pdf_begin_operation(ctx, e->pdfdoc, "Insert pages");
            fz_try(ctx) {
                for (int i = 0; i < n; i++) {
                    pdf_graft_mapped_page(ctx, map, afterPage + i, src, i);
                }
                pdf_end_operation(ctx, e->pdfdoc);
            }
            fz_catch(ctx) {
                pdf_abandon_operation(ctx, e->pdfdoc);
                fz_rethrow(ctx);
            }
            inserted = n;
        }
        fz_always(ctx) {
            pdf_drop_graft_map(ctx, map);
            pdf_drop_document(ctx, src);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            logf("EngineMupdfInsertPdfPages: failed to insert '%s' after page %d\n", path, afterPage);
            inserted = 0;
        }
    }
    if (needsPassword) {
        *needsPassword = locked;
    }
    if (inserted == 0) {
        return 0;
    }
    Vec<Annotation*> removed;
    SyncPagesAfterUndoRedo(e, removed);
    e->modifiedAnnotations = true;
    StartLoadingFileBytes(e);
    return inserted;
}

// Turns page pageNo by degrees (a multiple of 90, positive is clockwise) in the
// PDF, by its /Rotate. One undo step. The page's annotations go to removedOut:
// they come back when it loads again. The caller must stop renders first
bool EngineMupdfRotatePage(EngineBase* engine, int pageNo, int degrees, Vec<Annotation*>& removedOut) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc || e->HasChapters() || pageNo < 1 || pageNo > e->pageCount || degrees % 90 != 0) {
        return false;
    }
    auto* ctx = e->Ctx();
    {
        PageRenderScope scope(e);
        if (!RecordPageObjNums(scope)) {
            return false;
        }
    }
    bool ok = false;
    {
        ScopedRecursiveMutex docScope(&e->docLock);
        fz_var(ok);
        fz_try(ctx) {
            pdf_obj* page = pdf_lookup_page_obj(ctx, e->pdfdoc, pageNo - 1);
            int rotate = pdf_to_int(ctx, pdf_dict_get_inheritable(ctx, page, PDF_NAME(Rotate)));
            rotate = (((rotate + degrees) % 360) + 360) % 360;
            pdf_begin_operation(ctx, e->pdfdoc, "Rotate page");
            fz_try(ctx) {
                pdf_dict_put_int(ctx, page, PDF_NAME(Rotate), rotate);
                pdf_end_operation(ctx, e->pdfdoc);
            }
            fz_catch(ctx) {
                pdf_abandon_operation(ctx, e->pdfdoc);
                fz_rethrow(ctx);
            }
            ok = true;
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            logf("EngineMupdfRotatePage: failed for page %d\n", pageNo);
        }
    }
    if (!ok) {
        return false;
    }
    SyncPagesAfterUndoRedo(e, removedOut);
    e->modifiedAnnotations = true;
    StartLoadingFileBytes(e);
    return true;
}

// Undo / redo restores objects under our feet: MuPDF re-syncs each open page,
// which frees the pdf_annot of an annotation that went away and makes a fresh
// one for an annotation that came back. Bring our wrappers in line and drop
// every cached rendering of the page.
static void SyncPagesAfterUndoRedo(EngineMupdf* e, Vec<Annotation*>& removedOut) {
    e->lastInk = {};
    auto* ctx = e->Ctx();
    PageRenderScope scope(e);
    if (e->pageTreeEdited) {
        SyncPageGeometry(scope, removedOut);
    }
    ForEachPageInfo(e, [&](FzPageInfo* pi) {
        if (!pi || !pi->page) {
            return;
        }
        if (pi->annotsLoaded) {
            Vec<pdf_annot*> liveAnnots;
            Vec<pdf_annot*> liveWidgets;
            {
                ScopedRecursiveMutex docScope(&e->docLock);
                bool ok = false;
                fz_var(ok);
                fz_try(ctx) {
                    pdf_page* page = pdf_page_from_fz_page(ctx, pi->page);
                    for (pdf_annot* a = page ? pdf_first_annot(ctx, page) : nullptr; a; a = pdf_next_annot(ctx, a)) {
                        VecAppend(liveAnnots, a);
                    }
                    for (pdf_annot* a = page ? pdf_first_widget(ctx, page) : nullptr; a; a = pdf_next_widget(ctx, a)) {
                        VecAppend(liveWidgets, a);
                    }
                    ok = true;
                }
                fz_catch(ctx) {
                    fz_report_error(ctx);
                }
                if (!ok) {
                    return;
                }
            }
            ResyncWrapperList(e, pi->pageNo, pi->annotations, liveAnnots, removedOut);
            ResyncWrapperList(e, pi->pageNo, pi->widgets, liveWidgets, removedOut);
            {
                ScopedRecursiveMutex docScope(&e->docLock);
                RebuildCommentsFromAnnotations(ctx, pi);
            }
        }
        InvalidateFzPageAfterContentChange(scope, pi);
        e->InvalidateTextForPage(pi->pageNo);
    });
}

//--- merging PDFs

static pdf_document* OpenPdfForMerge(fz_context* ctx, const PdfMergeSource& src) {
    pdf_document* doc = pdf_open_document(ctx, CStrTemp(src.path));
    if (!pdf_needs_password(ctx, doc)) {
        return doc;
    }
    const char* pwd = len(src.password) > 0 ? CStrTemp(src.password) : "";
    if (!pdf_authenticate_password(ctx, doc, pwd)) {
        pdf_drop_document(ctx, doc);
        fz_throw(ctx, FZ_ERROR_ARGUMENT, "the PDF is password protected");
    }
    return doc;
}

// adds degrees to page pageIdx's /Rotate, which may be inherited from its parent
static void RotatePdfPage(fz_context* ctx, pdf_document* doc, int pageIdx, int degrees) {
    pdf_obj* page = pdf_lookup_page_obj(ctx, doc, pageIdx);
    int rotate = pdf_to_int(ctx, pdf_dict_get_inheritable(ctx, page, PDF_NAME(Rotate)));
    rotate = (((rotate + degrees) % 360) + 360) % 360;
    pdf_dict_put_int(ctx, page, PDF_NAME(Rotate), rotate);
}

struct PdfAdjustmentGeometry {
    fz_matrix transform;
    fz_rect output;
};

// Largest axis-aligned rectangle inside the transformed page. The preview
// and writer use the same bounds, including the empty corners when retained.
static fz_rect TrimAdjustedCorners(fz_rect bounds, float width, float height, float angle) {
    constexpr float kDegreesToRadians = 0.017453292519943295f;
    float s = fabsf(sinf(angle * kDegreesToRadians));
    float c = fabsf(cosf(angle * kDegreesToRadians));
    if (s < 0.0001f || c < 0.0001f) {
        return bounds;
    }
    float shortSide = std::min(width, height);
    float longSide = std::max(width, height);
    float w, h;
    if (shortSide <= 2 * s * c * longSide || fabsf(s - c) < 0.0001f) {
        w = shortSide / (2 * (width >= height ? s : c));
        h = shortSide / (2 * (width >= height ? c : s));
    } else {
        float cosDoubleAngle = c * c - s * s;
        w = (width * c - height * s) / cosDoubleAngle;
        h = (height * c - width * s) / cosDoubleAngle;
    }
    float x = (bounds.x0 + bounds.x1 - w) * 0.5f;
    float y = (bounds.y0 + bounds.y1 - h) * 0.5f;
    return {x, y, x + w, y + h};
}

static PdfAdjustmentGeometry PageAdjustmentGeometry(fz_rect source, PdfPageAdjustment adjustment) {
    bool flipX = adjustment.flip == PdfPageFlip::Horizontal || adjustment.flip == PdfPageFlip::Both;
    bool flipY = adjustment.flip == PdfPageFlip::Vertical || adjustment.flip == PdfPageFlip::Both;
    fz_matrix flip = fz_scale(flipX ? -1.f : 1.f, flipY ? -1.f : 1.f);
    fz_matrix transform = fz_concat(flip, fz_rotate(adjustment.angle));
    fz_rect bounds = fz_transform_rect(source, transform);
    if (adjustment.trimCorners) {
        bounds = TrimAdjustedCorners(bounds, source.x1 - source.x0, source.y1 - source.y0, adjustment.angle);
    }
    return {fz_concat(transform, fz_translate(-bounds.x0, -bounds.y0)),
            {0, 0, bounds.x1 - bounds.x0, bounds.y1 - bounds.y0}};
}

Pixmap* RenderPdfAdjustment(EngineBase* engine, int pageNo, PdfPageAdjustment adjustment, int maxSize) {
    if (!EngineMupdfIsPdf(engine) || pageNo < 1 || pageNo > engine->PageCount() || maxSize < 1 ||
        !isfinite(adjustment.angle)) {
        return nullptr;
    }
    auto* e = AsEngineMupdf(engine);
    auto* ctx = e->Ctx();
    ScopedMutex renderScope(&e->renderLock);
    ScopedRecursiveMutex docScope(&e->docLock);
    pdf_page* page = nullptr;
    fz_device* device = nullptr;
    fz_path* clip = nullptr;
    PageRenderTarget target;
    Pixmap* result = nullptr;
    fz_var(page);
    fz_var(device);
    fz_var(clip);
    fz_var(target);
    fz_var(result);
    fz_try(ctx) {
        page = pdf_load_page(ctx, e->pdfdoc, pageNo - 1);
        fz_rect source = pdf_bound_page(ctx, page, FZ_CROP_BOX);
        auto geometry = PageAdjustmentGeometry(source, adjustment);
        float longSide = std::max(geometry.output.x1, geometry.output.y1);
        if (!(longSide > 0) || !isfinite(longSide)) {
            break;
        }
        float zoom = maxSize / longSide;
        fz_matrix scale = fz_scale(zoom, zoom);
        fz_irect bounds = fz_round_rect(fz_transform_rect(geometry.output, scale));
        if (NewRenderTarget(ctx, bounds, RenderBuffer::Dib, target)) {
            fz_clear_pixmap_with_value(ctx, target.fz, 255);
            device = fz_new_draw_device(ctx, scale, target.fz);
            clip = fz_new_path(ctx);
            fz_rectto(ctx, clip, source.x0, source.y0, source.x1, source.y1);
            fz_clip_path(ctx, device, clip, 0, geometry.transform, fz_infinite_rect);
            pdf_run_page_with_usage(ctx, page, device, geometry.transform, "View", nullptr);
            fz_pop_clip(ctx, device);
            fz_close_device(ctx, device);
            result = target.pixmap;
            target.pixmap = nullptr;
        }
    }
    fz_always(ctx) {
        fz_drop_path(ctx, clip);
        fz_drop_device(ctx, device);
        FreeRenderTarget(ctx, target);
        fz_drop_page(ctx, (fz_page*)page);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return result;
}

static void AppendPdfMatrix(fz_context* ctx, fz_buffer* buffer, fz_matrix m) {
    fz_append_printf(ctx, buffer, "%g %g %g %g %g %g cm\n", m.a, m.b, m.c, m.d, m.e, m.f);
}

static void AppendPdfClip(fz_context* ctx, fz_buffer* buffer, fz_rect clip) {
    fz_append_printf(ctx, buffer, "%g %g %g %g re W n\n", clip.x0, clip.y0, clip.x1 - clip.x0, clip.y1 - clip.y0);
}

// Wrap a fresh Contents array so pages that share the original one stay unchanged.
static void TransformPdfContents(fz_context* ctx, pdf_document* doc, pdf_obj* page, fz_rect clip, fz_matrix m) {
    auto* contents = pdf_keep_obj(ctx, pdf_dict_get(ctx, page, PDF_NAME(Contents)));
    if (!contents) {
        return;
    }
    fz_buffer* buffer = nullptr;
    fz_var(buffer);
    fz_try(ctx) {
        buffer = fz_new_buffer(ctx, 128);
        fz_append_printf(ctx, buffer, "q\n");
        AppendPdfMatrix(ctx, buffer, m);
        AppendPdfClip(ctx, buffer, clip);
        auto* array = pdf_dict_put_array(ctx, page, PDF_NAME(Contents), 3);
        pdf_array_push_drop(ctx, array, pdf_add_stream(ctx, doc, buffer, nullptr, 0));
        if (pdf_is_array(ctx, contents)) {
            int n = pdf_array_len(ctx, contents);
            for (int i = 0; i < n; i++) {
                pdf_array_push(ctx, array, pdf_array_get(ctx, contents, i));
            }
        } else {
            pdf_array_push(ctx, array, contents);
        }
        fz_drop_buffer(ctx, buffer);
        buffer = nullptr;
        buffer = fz_new_buffer_from_copied_data(ctx, (const u8*)"Q\n", 2);
        pdf_array_push_drop(ctx, array, pdf_add_stream(ctx, doc, buffer, nullptr, 0));
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, buffer);
        pdf_drop_obj(ctx, contents);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

// The viewer fits an appearance's transformed BBox to its annotation Rect.
// Put that original mapping and the page transform in a new form, so a
// rotated or mirrored appearance still fits the new Rect without stretching.
static pdf_obj* TransformPdfAppearance(fz_context* ctx, pdf_document* doc, pdf_obj* appearance, fz_rect oldRect,
                                       fz_rect newRect, fz_matrix transform, fz_rect clip) {
    fz_rect box = pdf_to_rect(ctx, pdf_dict_get(ctx, appearance, PDF_NAME(BBox)));
    auto* matrix = pdf_dict_get(ctx, appearance, PDF_NAME(Matrix));
    if (matrix) {
        box = fz_transform_rect(box, pdf_to_matrix(ctx, matrix));
    }
    float width = box.x1 - box.x0;
    float height = box.y1 - box.y0;
    float sx = width > 0 ? (oldRect.x1 - oldRect.x0) / width : 1;
    float sy = height > 0 ? (oldRect.y1 - oldRect.y0) / height : 1;
    fz_matrix fit = {sx, 0, 0, sy, oldRect.x0 - sx * box.x0, oldRect.y0 - sy * box.y0};
    pdf_obj* dict = nullptr;
    pdf_obj* result = nullptr;
    fz_buffer* buffer = nullptr;
    fz_var(dict);
    fz_var(result);
    fz_var(buffer);
    fz_try(ctx) {
        dict = pdf_new_dict(ctx, doc, 4);
        pdf_dict_put(ctx, dict, PDF_NAME(Type), PDF_NAME(XObject));
        pdf_dict_put(ctx, dict, PDF_NAME(Subtype), PDF_NAME(Form));
        pdf_dict_put_rect(ctx, dict, PDF_NAME(BBox), newRect);
        auto* resources = pdf_dict_put_dict(ctx, dict, PDF_NAME(Resources), 1);
        auto* objects = pdf_dict_put_dict(ctx, resources, PDF_NAME(XObject), 1);
        pdf_dict_puts(ctx, objects, "Source", appearance);
        buffer = fz_new_buffer(ctx, 80);
        fz_append_printf(ctx, buffer, "q\n");
        AppendPdfMatrix(ctx, buffer, transform);
        AppendPdfClip(ctx, buffer, clip);
        AppendPdfMatrix(ctx, buffer, fit);
        fz_append_printf(ctx, buffer, "/Source Do\nQ\n");
        result = pdf_add_stream(ctx, doc, buffer, dict, 0);
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, buffer);
        pdf_drop_obj(ctx, dict);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
    return result;
}

static void TransformPdfAppearances(fz_context* ctx, pdf_document* doc, pdf_obj* annot, fz_rect oldRect,
                                    fz_rect newRect, fz_matrix transform, fz_rect clip) {
    auto* old = pdf_keep_obj(ctx, pdf_dict_get(ctx, annot, PDF_NAME(AP)));
    int n = pdf_dict_len(ctx, old);
    if (n == 0) {
        pdf_drop_obj(ctx, old);
        return;
    }
    fz_try(ctx) {
        auto* updated = pdf_dict_put_dict(ctx, annot, PDF_NAME(AP), n);
        for (int i = 0; i < n; i++) {
            auto* key = pdf_dict_get_key(ctx, old, i);
            auto* value = pdf_dict_get_val(ctx, old, i);
            if (pdf_is_stream(ctx, value)) {
                pdf_dict_put_drop(ctx, updated, key,
                                  TransformPdfAppearance(ctx, doc, value, oldRect, newRect, transform, clip));
                continue;
            }
            int nStates = pdf_dict_len(ctx, value);
            auto* states = pdf_dict_put_dict(ctx, updated, key, nStates);
            for (int j = 0; j < nStates; j++) {
                auto* state = pdf_dict_get_key(ctx, value, j);
                auto* form = pdf_dict_get_val(ctx, value, j);
                if (pdf_is_stream(ctx, form)) {
                    pdf_dict_put_drop(ctx, states, state,
                                      TransformPdfAppearance(ctx, doc, form, oldRect, newRect, transform, clip));
                }
            }
        }
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, old);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

static void AppendTransformedPdfPoints(fz_context* ctx, pdf_obj* updated, pdf_obj* points, fz_matrix transform) {
    int n = pdf_array_len(ctx, points);
    for (int i = 0; i + 1 < n; i += 2) {
        fz_point point{pdf_array_get_real(ctx, points, i), pdf_array_get_real(ctx, points, i + 1)};
        point = fz_transform_point(point, transform);
        pdf_array_push_real(ctx, updated, point.x);
        pdf_array_push_real(ctx, updated, point.y);
    }
}

static void TransformPdfAnnotation(fz_context* ctx, pdf_document* doc, pdf_obj* annot, fz_matrix transform,
                                   fz_rect clip) {
    auto* rect = pdf_dict_get(ctx, annot, PDF_NAME(Rect));
    if (rect) {
        fz_rect oldRect = pdf_to_rect(ctx, rect);
        fz_rect newRect = fz_transform_rect(oldRect, transform);
        TransformPdfAppearances(ctx, doc, annot, oldRect, newRect, transform, clip);
        pdf_dict_put_rect(ctx, annot, PDF_NAME(Rect), newRect);
    }
    pdf_obj* keys[] = {PDF_NAME(QuadPoints), PDF_NAME(Vertices), PDF_NAME(L), PDF_NAME(CL)};
    for (auto* key : keys) {
        auto* points = pdf_keep_obj(ctx, pdf_dict_get(ctx, annot, key));
        if (!points) {
            continue;
        }
        fz_try(ctx) {
            auto* updated = pdf_dict_put_array(ctx, annot, key, pdf_array_len(ctx, points));
            AppendTransformedPdfPoints(ctx, updated, points, transform);
        }
        fz_always(ctx) {
            pdf_drop_obj(ctx, points);
        }
        fz_catch(ctx) {
            fz_rethrow(ctx);
        }
    }
    auto* strokes = pdf_keep_obj(ctx, pdf_dict_get(ctx, annot, PDF_NAME(InkList)));
    if (!strokes) {
        return;
    }
    fz_try(ctx) {
        int n = pdf_array_len(ctx, strokes);
        auto* ink = pdf_dict_put_array(ctx, annot, PDF_NAME(InkList), n);
        for (int i = 0; i < n; i++) {
            auto* stroke = pdf_array_get(ctx, strokes, i);
            auto* points = pdf_new_array(ctx, doc, pdf_array_len(ctx, stroke));
            pdf_array_push_drop(ctx, ink, points);
            AppendTransformedPdfPoints(ctx, points, stroke, transform);
        }
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, strokes);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

struct AdjustedPdfPage {
    int objectNo = 0;
    fz_matrix transform;
    fz_rect source;
};

static AdjustedPdfPage TransformPageAnnotations(fz_context* ctx, pdf_document* doc, pdf_obj* page, fz_matrix transform,
                                                fz_rect source) {
    auto* annots = pdf_dict_get(ctx, page, PDF_NAME(Annots));
    int n = pdf_array_len(ctx, annots);
    for (int i = 0; i < n; i++) {
        TransformPdfAnnotation(ctx, doc, pdf_array_get(ctx, annots, i), transform, source);
    }
    return {pdf_to_num(ctx, page), transform, source};
}

static PdfAdjustmentGeometry ResizeGeometry(fz_rect visible, const PdfPageResize& resize) {
    float w = visible.x1 - visible.x0;
    float h = visible.y1 - visible.y0;
    bool margins = resize.size.IsEmpty();
    float width = margins ? w + resize.left + resize.right : resize.size.dx;
    float height = margins ? h + resize.top + resize.bottom : resize.size.dy;
    float scale = margins || resize.center ? 1.f : std::min(width / w, height / h);
    float x = margins && !resize.center ? resize.left : (width - w * scale) / 2;
    float y = margins && !resize.center ? resize.top : (height - h * scale) / 2;
    return {{scale, 0, 0, scale, x - visible.x0 * scale, y - visible.y0 * scale}, {0, 0, width, height}};
}

static AdjustedPdfPage AdjustPdfPage(fz_context* ctx, pdf_document* doc, int index, PdfPageAdjustment adjustment,
                                     const PdfPageResize* resize = nullptr) {
    float quarter = roundf(adjustment.angle / 90.f);
    if (!resize && adjustment.flip == PdfPageFlip::None && adjustment.angle == quarter * 90.f) {
        RotatePdfPage(ctx, doc, index, (int)quarter * 90);
        return {};
    }
    auto* page = pdf_lookup_page_obj(ctx, doc, index);
    fz_rect source{};
    fz_matrix pageTransform{};
    pdf_page_obj_transform(ctx, page, &source, &pageTransform);
    auto visible = fz_transform_rect(source, pageTransform);
    auto geometry = resize ? ResizeGeometry(visible, *resize) : PageAdjustmentGeometry(visible, adjustment);
    auto* unitObj = pdf_dict_get(ctx, page, PDF_NAME(UserUnit));
    float unit = unitObj ? pdf_to_real(ctx, unitObj) : 1.f;
    if (!(unit > 0) || !isfinite(unit)) {
        unit = 1.f;
    }
    float width = geometry.output.x1 / unit;
    float height = geometry.output.y1 / unit;
    if (!(width > 0 && height > 0) || !isfinite(width) || !isfinite(height)) {
        fz_throw(ctx, FZ_ERROR_ARGUMENT, "invalid adjusted page bounds");
    }
    fz_matrix output = {1.f / unit, 0, 0, -1.f / unit, 0, height};
    fz_matrix transform = fz_concat(fz_concat(pageTransform, geometry.transform), output);
    fz_rect bounds = {0, 0, width, height};
    TransformPdfContents(ctx, doc, page, source, transform);
    pdf_obj* boxes[] = {PDF_NAME(BleedBox), PDF_NAME(TrimBox), PDF_NAME(ArtBox)};
    for (auto* key : boxes) {
        auto* box = pdf_dict_get_inheritable(ctx, page, key);
        if (box) {
            fz_rect updated = fz_intersect_rect(bounds, fz_transform_rect(pdf_to_rect(ctx, box), transform));
            pdf_dict_put_rect(ctx, page, key, fz_is_empty_rect(updated) ? bounds : updated);
        }
    }
    pdf_dict_put_rect(ctx, page, PDF_NAME(MediaBox), bounds);
    pdf_dict_put_rect(ctx, page, PDF_NAME(CropBox), bounds);
    pdf_dict_put_int(ctx, page, PDF_NAME(Rotate), 0);
    return TransformPageAnnotations(ctx, doc, page, transform, source);
}

static pdf_obj* AdjustPdfDestination(fz_context* ctx, pdf_document* doc, pdf_obj* dest,
                                     const Vec<AdjustedPdfPage>& adjusted) {
    if (!pdf_is_array(ctx, dest)) {
        return nullptr;
    }
    auto* target = pdf_array_get(ctx, dest, 0);
    auto* mode = pdf_array_get(ctx, dest, 1);
    const AdjustedPdfPage* page = nullptr;
    int number = pdf_to_num(ctx, target);
    for (const auto& candidate : adjusted) {
        if (candidate.objectNo == number) {
            page = &candidate;
            break;
        }
    }
    if (!page || mode == PDF_NAME(Fit) || mode == PDF_NAME(FitB)) {
        return nullptr;
    }
    if (mode == PDF_NAME(XYZ) && !pdf_array_get(ctx, dest, 2) && !pdf_array_get(ctx, dest, 3)) {
        return nullptr;
    }
    auto* result = pdf_new_array(ctx, doc, 6);
    fz_try(ctx) {
        pdf_array_push(ctx, result, target);
        if (mode == PDF_NAME(FitR)) {
            fz_rect rect = {pdf_array_get_real(ctx, dest, 2), pdf_array_get_real(ctx, dest, 3),
                            pdf_array_get_real(ctx, dest, 4), pdf_array_get_real(ctx, dest, 5)};
            rect = fz_transform_rect(rect, page->transform);
            pdf_array_push(ctx, result, mode);
            for (float value : {rect.x0, rect.y0, rect.x1, rect.y1}) {
                pdf_array_push_real(ctx, result, value);
            }
        } else {
            fz_point point = {page->source.x0, page->source.y1};
            pdf_obj* zoom = nullptr;
            if (mode == PDF_NAME(XYZ)) {
                auto* x = pdf_array_get(ctx, dest, 2);
                auto* y = pdf_array_get(ctx, dest, 3);
                point.x = x ? pdf_to_real(ctx, x) : point.x;
                point.y = y ? pdf_to_real(ctx, y) : point.y;
                zoom = pdf_array_get(ctx, dest, 4);
            } else if (mode == PDF_NAME(FitV) || mode == PDF_NAME(FitBV)) {
                auto* x = pdf_array_get(ctx, dest, 2);
                point.x = x ? pdf_to_real(ctx, x) : point.x;
            } else if (mode == PDF_NAME(FitH) || mode == PDF_NAME(FitBH)) {
                auto* y = pdf_array_get(ctx, dest, 2);
                point.y = y ? pdf_to_real(ctx, y) : point.y;
            }
            point = fz_transform_point(point, page->transform);
            pdf_array_push(ctx, result, PDF_NAME(XYZ));
            pdf_array_push_real(ctx, result, point.x);
            pdf_array_push_real(ctx, result, point.y);
            pdf_array_push(ctx, result, zoom);
        }
    }
    fz_catch(ctx) {
        pdf_drop_obj(ctx, result);
        fz_rethrow(ctx);
    }
    return result;
}

static void AdjustDestinationKey(fz_context* ctx, pdf_document* doc, pdf_obj* owner, pdf_obj* key,
                                 const Vec<AdjustedPdfPage>& adjusted) {
    auto* dest = pdf_dict_get(ctx, owner, key);
    auto* result = AdjustPdfDestination(ctx, doc, dest, adjusted);
    if (result) {
        pdf_dict_put_drop(ctx, owner, key, result);
    }
}

static pdf_obj* AdjustDestinationDict(fz_context* ctx, pdf_document* doc, pdf_obj* dict,
                                      const Vec<AdjustedPdfPage>& adjusted) {
    auto* dest = AdjustPdfDestination(ctx, doc, pdf_dict_get(ctx, dict, PDF_NAME(D)), adjusted);
    if (!dest) {
        return nullptr;
    }
    pdf_obj* copy = nullptr;
    fz_var(copy);
    fz_try(ctx) {
        copy = pdf_copy_dict(ctx, dict);
        pdf_dict_put(ctx, copy, PDF_NAME(D), dest);
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, dest);
    }
    fz_catch(ctx) {
        pdf_drop_obj(ctx, copy);
        fz_rethrow(ctx);
    }
    return copy;
}

static void AdjustActionKey(fz_context* ctx, pdf_document* doc, pdf_obj* owner, pdf_obj* key,
                            const Vec<AdjustedPdfPage>& adjusted) {
    auto* action = pdf_dict_get(ctx, owner, key);
    if (pdf_dict_get(ctx, action, PDF_NAME(S)) == PDF_NAME(GoTo)) {
        if (auto* result = AdjustDestinationDict(ctx, doc, action, adjusted)) {
            pdf_dict_put_drop(ctx, owner, key, result);
        }
    }
}

static pdf_obj* AdjustNamedDestination(fz_context* ctx, pdf_document* doc, pdf_obj* dest,
                                       const Vec<AdjustedPdfPage>& adjusted) {
    if (pdf_is_array(ctx, dest)) {
        return AdjustPdfDestination(ctx, doc, dest, adjusted);
    }
    return AdjustDestinationDict(ctx, doc, dest, adjusted);
}

static void AdjustNamedDestinations(fz_context* ctx, pdf_document* doc, pdf_obj* tree,
                                    const Vec<AdjustedPdfPage>& adjusted) {
    Vec<pdf_obj*> pending;
    Vec<pdf_obj*> visited;
    fz_var(pending);
    fz_var(visited);
    fz_try(ctx) {
        if (tree) {
            VecAppend(pending, tree);
        }
        while (len(pending) > 0) {
            auto* item = pdf_resolve_indirect(ctx, VecPop(pending));
            if (!item || VecContains(visited, item)) {
                continue;
            }
            VecAppend(visited, item);
            auto* names = pdf_dict_get(ctx, item, PDF_NAME(Names));
            for (int i = 1, n = pdf_array_len(ctx, names); i < n; i += 2) {
                auto* dest = pdf_array_get(ctx, names, i);
                if (auto* result = AdjustNamedDestination(ctx, doc, dest, adjusted)) {
                    pdf_array_put_drop(ctx, names, i, result);
                }
            }
            auto* kids = pdf_dict_get(ctx, item, PDF_NAME(Kids));
            for (int i = 0, n = pdf_array_len(ctx, kids); i < n; i++) {
                VecAppend(pending, pdf_array_get(ctx, kids, i));
            }
        }
    }
    fz_always(ctx) {
        VecReset(pending);
        VecReset(visited);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

static void AdjustOutlineDestinations(fz_context* ctx, pdf_document* doc, pdf_obj* outlines,
                                      const Vec<AdjustedPdfPage>& adjusted) {
    Vec<pdf_obj*> pending;
    Vec<pdf_obj*> visited;
    fz_var(pending);
    fz_var(visited);
    fz_try(ctx) {
        if (auto* first = pdf_dict_get(ctx, outlines, PDF_NAME(First))) {
            VecAppend(pending, first);
        }
        while (len(pending) > 0) {
            auto* item = pdf_resolve_indirect(ctx, VecPop(pending));
            if (!item || VecContains(visited, item)) {
                continue;
            }
            VecAppend(visited, item);
            AdjustDestinationKey(ctx, doc, item, PDF_NAME(Dest), adjusted);
            AdjustActionKey(ctx, doc, item, PDF_NAME(A), adjusted);
            for (auto* key : {PDF_NAME(Next), PDF_NAME(First)}) {
                if (auto* child = pdf_dict_get(ctx, item, key)) {
                    VecAppend(pending, child);
                }
            }
        }
    }
    fz_always(ctx) {
        VecReset(pending);
        VecReset(visited);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

static void AdjustPdfDestinations(fz_context* ctx, pdf_document* doc, const Vec<AdjustedPdfPage>& adjusted) {
    auto* root = pdf_dict_get(ctx, pdf_trailer(ctx, doc), PDF_NAME(Root));
    auto* openAction = pdf_dict_gets(ctx, root, "OpenAction");
    auto* result = AdjustPdfDestination(ctx, doc, openAction, adjusted);
    if (result) {
        pdf_dict_puts_drop(ctx, root, "OpenAction", result);
    } else if (pdf_dict_get(ctx, openAction, PDF_NAME(S)) == PDF_NAME(GoTo)) {
        if (auto* action = AdjustDestinationDict(ctx, doc, openAction, adjusted)) {
            pdf_dict_puts_drop(ctx, root, "OpenAction", action);
        }
    }
    auto* dests = pdf_dict_get(ctx, root, PDF_NAME(Dests));
    for (int i = 0, n = pdf_dict_len(ctx, dests); i < n; i++) {
        auto* dest = pdf_dict_get_val(ctx, dests, i);
        result = AdjustNamedDestination(ctx, doc, dest, adjusted);
        if (result) {
            pdf_dict_put_drop(ctx, dests, pdf_dict_get_key(ctx, dests, i), result);
        }
    }
    auto* names = pdf_dict_get(ctx, root, PDF_NAME(Names));
    AdjustNamedDestinations(ctx, doc, pdf_dict_get(ctx, names, PDF_NAME(Dests)), adjusted);
    auto* outlines = pdf_dict_get(ctx, root, PDF_NAME(Outlines));
    AdjustOutlineDestinations(ctx, doc, outlines, adjusted);
    for (int i = 0, n = pdf_count_pages(ctx, doc); i < n; i++) {
        auto* page = pdf_lookup_page_obj(ctx, doc, i);
        auto* annots = pdf_dict_get(ctx, page, PDF_NAME(Annots));
        for (int j = 0, count = pdf_array_len(ctx, annots); j < count; j++) {
            auto* annot = pdf_array_get(ctx, annots, j);
            AdjustDestinationKey(ctx, doc, annot, PDF_NAME(Dest), adjusted);
            AdjustActionKey(ctx, doc, annot, PDF_NAME(A), adjusted);
        }
    }
}

static bool SaveTransformedPdf(EngineBase* engine, const Vec<int>& pages, PdfPageAdjustment adjustment,
                               const PdfPageResize* resize, Str destPath) {
    auto* e = AsEngineMupdf(engine);
    if (!e || !EngineMupdfIsPdf(engine) || !len(pages) || !len(destPath) || path::IsSame(destPath, e->FilePath()) ||
        !isfinite(adjustment.angle) || fabsf(adjustment.angle) > 180.f) {
        return false;
    }
    Vec<u8> selected;
    VecAppendBlanks(selected, e->PageCount());
    for (int page : pages) {
        if (page < 1 || page > len(selected)) {
            return false;
        }
        selected[page - 1] = 1;
    }
    static AtomicInt nextTempId = 0;
    TempStr tmpPath =
        MakeUniqueFilePathTemp(fmt("%s.%llu.%d.tmp", destPath, GetCurrProcessId(), AtomicIntAdd(&nextTempId, 1)));
    auto* ctx = e->Ctx();
    ScopedRecursiveMutex scope(&e->docLock);
    Vec<AdjustedPdfPage> adjusted;
    pdf_document* copy = nullptr;
    bool ok = false;
    fz_var(copy);
    fz_var(ok);
    fz_try(ctx) {
        copy = CopyPdfForPageEdit(ctx, e->pdfdoc);
        for (int i = 0; i < len(selected); i++) {
            if (selected[i]) {
                auto page = AdjustPdfPage(ctx, copy, i, adjustment, resize);
                if (page.objectNo) {
                    VecAppend(adjusted, page);
                }
            }
        }
        if (len(adjusted)) {
            AdjustPdfDestinations(ctx, copy, adjusted);
        }
        pdf_write_options opts = gPdfDefaultWriteOptions;
        opts.do_incremental = 0;
        opts.do_compress = 1;
        pdf_save_document(ctx, copy, CStrTemp(tmpPath), &opts);
        ok = file::RenameReplace(destPath, tmpPath);
    }
    fz_always(ctx) {
        pdf_drop_document(ctx, copy);
    }
    fz_catch(ctx) {
        logf("SaveTransformedPdf: '%s': %s\n", destPath, Str(fz_caught_message(ctx)));
    }
    if (!ok) {
        file::Delete(tmpPath);
    }
    return ok;
}

bool SaveAdjustedPdf(EngineBase* engine, const Vec<int>& pages, PdfPageAdjustment adjustment, Str destPath) {
    return SaveTransformedPdf(engine, pages, adjustment, nullptr, destPath);
}

bool EngineMupdfResizePages(EngineBase* engine, const Vec<int>& pages, const PdfPageResize& resize, Str destPath) {
    return SaveTransformedPdf(engine, pages, {}, &resize, destPath);
}

// A form isolates each cell's resources and clips it to its original CropBox.
// Work in displayed points until the final flip into the sheet's PDF space.
static void PlaceSheetCell(fz_context* ctx, pdf_document* dest, pdf_graft_map* map, pdf_document* src, pdf_obj* objects,
                           fz_buffer* commands, int pageNo, int slot, const PdfSheetLayout& sheet) {
    auto* page = pdf_lookup_page_obj(ctx, src, pageNo - 1);
    auto* contents = pdf_dict_get(ctx, page, PDF_NAME(Contents));
    if (!contents) {
        return;
    }
    fz_rect box{};
    fz_matrix ctm{};
    pdf_page_obj_transform(ctx, page, &box, &ctm);
    float pitchX = (sheet.size.dx - 2 * sheet.margin + sheet.gutter) / sheet.columns;
    float pitchY = (sheet.size.dy - 2 * sheet.margin + sheet.gutter) / sheet.rows;
    float width = pitchX - sheet.gutter;
    float height = pitchY - sheet.gutter;
    fz_rect visible = fz_transform_rect(box, ctm);
    float w = visible.x1 - visible.x0;
    float h = visible.y1 - visible.y0;
    float scale = std::min(width / w, height / h);
    float turned = std::min(width / h, height / w);
    if (sheet.autoRotate && turned > scale) {
        ctm = fz_concat(ctm, fz_rotate(90));
        visible = fz_transform_rect(box, ctm);
        std::swap(w, h);
        scale = turned;
    }
    if (!isfinite(scale) || scale <= 0) {
        fz_throw(ctx, FZ_ERROR_ARGUMENT, "invalid sheet dimensions");
    }
    float x = sheet.margin + (slot % sheet.columns) * pitchX + (width - w * scale) / 2;
    float y = sheet.margin + (slot / sheet.columns) * pitchY + (height - h * scale) / 2;
    fz_matrix place = {scale, 0, 0, -scale, x - visible.x0 * scale, sheet.size.dy - y + visible.y0 * scale};
    fz_stream* stm = nullptr;
    fz_buffer* data = nullptr;
    pdf_obj* resources = nullptr;
    pdf_obj* form = nullptr;
    fz_var(stm);
    fz_var(data);
    fz_var(resources);
    fz_var(form);
    fz_try(ctx) {
        stm = pdf_open_contents_stream(ctx, src, contents);
        data = fz_read_all(ctx, stm, 1024);
        auto* res = pdf_dict_get_inheritable(ctx, page, PDF_NAME(Resources));
        resources = pdf_graft_mapped_object(ctx, map, res);
        form = pdf_new_xobject(ctx, dest, box, fz_concat(ctm, place), resources, data);
        if (auto* group = pdf_dict_get(ctx, page, PDF_NAME(Group))) {
            pdf_dict_put_drop(ctx, form, PDF_NAME(Group), pdf_graft_mapped_object(ctx, map, group));
        }
        char name[16];
        snprintf(name, sizeof(name), "P%d", slot);
        pdf_dict_puts(ctx, objects, name, form);
        if (commands) fz_append_printf(ctx, commands, "q /%s Do Q\n", name);
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, form);
        pdf_drop_obj(ctx, resources);
        fz_drop_buffer(ctx, data);
        fz_drop_stream(ctx, stm);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

// Poster pitch is the printable area less the strip repeated on both sheets.
// Use the same calculation in the live preview and when writing the PDF.
bool PdfPosterGridForPage(SizeF page, const PdfSheetLayout& s, PdfPosterGrid& g) {
    g.stepX = s.size.dx - 2 * s.margin - s.overlap;
    g.stepY = s.size.dy - 2 * s.margin - s.overlap;
    if (!(page.dx > 0 && page.dy > 0 && g.stepX > 0 && g.stepY > 0 && s.overlap >= 0)) return false;
    g.columns = s.columns;
    g.rows = s.rows;
    g.scale = s.posterScale;
    if (g.scale > 0) {
        float nx = ceilf((page.dx * g.scale - s.overlap) / g.stepX);
        float ny = ceilf((page.dy * g.scale - s.overlap) / g.stepY);
        if (!isfinite(nx) || !isfinite(ny) || nx > 100 || ny > 100) return false;
        g.columns = std::max(1, (int)nx);
        g.rows = std::max(1, (int)ny);
    }
    if (g.columns < 1 || g.rows < 1 || g.columns > 100 || g.rows > 100) return false;
    float w = g.stepX * g.columns + s.overlap;
    float h = g.stepY * g.rows + s.overlap;
    if (g.scale == 0) g.scale = std::min(w / page.dx, h / page.dy);
    if (!isfinite(g.scale) || g.scale <= 0) return false;
    g.offsetX = (w - page.dx * g.scale) / 2;
    g.offsetY = (h - page.dy * g.scale) / 2;
    return true;
}

static void AddPosterTile(fz_context* ctx, pdf_document* dest, pdf_obj* res, int pageNo, const PdfSheetLayout& s,
                          const PdfPosterGrid& g, int col, int row, float pageHeight) {
    fz_buffer* cmd = nullptr;
    pdf_obj* page = nullptr;
    fz_var(cmd);
    fz_var(page);
    fz_try(ctx) {
        cmd = fz_new_buffer(ctx, 256);
        float w = s.size.dx, h = s.size.dy, m = s.margin;
        float x = m + g.offsetX - col * g.stepX;
        float y = h - m - g.offsetY + row * g.stepY - pageHeight * g.scale;
        auto* objects = pdf_dict_get(ctx, res, PDF_NAME(XObject));
        if (pdf_dict_gets(ctx, objects, "P0")) {
            fz_append_printf(ctx, cmd, "q %g %g %g %g re W n %g 0 0 %g %g %g cm /P0 Do Q\n", m, m, w - 2 * m, h - 2 * m,
                             g.scale, g.scale, x, y);
        }
        if (s.cutMarks) {
            // Trim halfway across each shared strip. Marks stay outside the artwork.
            float half = s.overlap / 2;
            fz_append_printf(ctx, cmd, "q 0 G 0.4 w\n");
            for (float dx : {m + (col ? half : 0), w - m - (col + 1 < g.columns ? half : 0)}) {
                fz_append_printf(ctx, cmd, "%g %g m %g %g l %g %g m %g %g l\n", dx, m - 9, dx, m - 1, dx, h - m + 1, dx,
                                 h - m + 9);
            }
            for (float dy : {m + (row + 1 < g.rows ? half : 0), h - m - (row ? half : 0)}) {
                fz_append_printf(ctx, cmd, "%g %g m %g %g l %g %g m %g %g l\n", m - 9, dy, m - 1, dy, w - m + 1, dy,
                                 w - m + 9, dy);
            }
            fz_append_printf(ctx, cmd, "S Q\n");
        }
        if (s.labels) {
            fz_append_printf(ctx, cmd, "BT /F1 8 Tf %g 10 Td (Page %d   Row %d/%d   Column %d/%d) Tj ET\n", m + 12,
                             pageNo, row + 1, g.rows, col + 1, g.columns);
        }
        page = pdf_add_page(ctx, dest, {0, 0, w, h}, 0, res, cmd);
        pdf_insert_page(ctx, dest, -1, page);
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, page);
        fz_drop_buffer(ctx, cmd);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

// One vector form per source page, shared by every tile including its overlap.
static void AddPoster(fz_context* ctx, pdf_document* dest, pdf_graft_map* map, pdf_document* src, int pageNo,
                      const PdfSheetLayout& sheet) {
    auto* obj = pdf_lookup_page_obj(ctx, src, pageNo - 1);
    fz_rect box{};
    fz_matrix ctm{};
    pdf_page_obj_transform(ctx, obj, &box, &ctm);
    box = fz_transform_rect(box, ctm);
    PdfSheetLayout full;
    full.size = {box.x1 - box.x0, box.y1 - box.y0};
    PdfPosterGrid grid;
    if (!PdfPosterGridForPage(full.size, sheet, grid) ||
        pdf_count_pages(ctx, dest) + grid.rows * grid.columns > 10000) {
        fz_throw(ctx, FZ_ERROR_ARGUMENT, "invalid poster dimensions");
    }
    pdf_obj* res = nullptr;
    fz_font* font = nullptr;
    fz_var(res);
    fz_var(font);
    fz_try(ctx) {
        res = pdf_new_dict(ctx, dest, 2);
        auto* objects = pdf_dict_put_dict(ctx, res, PDF_NAME(XObject), 1);
        PlaceSheetCell(ctx, dest, map, src, objects, nullptr, pageNo, 0, full);
        if (sheet.labels) {
            auto* fonts = pdf_dict_put_dict(ctx, res, PDF_NAME(Font), 1);
            font = fz_new_base14_font(ctx, "Helvetica");
            pdf_dict_puts_drop(ctx, fonts, "F1", pdf_add_simple_font(ctx, dest, font, PDF_SIMPLE_ENCODING_LATIN));
        }
        for (int row = 0; row < grid.rows; row++) {
            for (int col = 0; col < grid.columns; col++) {
                AddPosterTile(ctx, dest, res, pageNo, sheet, grid, col, row, full.size.dy);
            }
        }
    }
    fz_always(ctx) {
        fz_drop_font(ctx, font);
        pdf_drop_obj(ctx, res);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

static void AddSheet(fz_context* ctx, pdf_document* dest, pdf_graft_map* map, pdf_document* src, const int* cells,
                     const PdfSheetLayout& sheet) {
    pdf_obj* res = nullptr;
    pdf_obj* page = nullptr;
    fz_buffer* commands = nullptr;
    fz_var(res);
    fz_var(page);
    fz_var(commands);
    fz_try(ctx) {
        int n = sheet.columns * sheet.rows;
        res = pdf_new_dict(ctx, dest, 1);
        auto* objects = pdf_dict_put_dict(ctx, res, PDF_NAME(XObject), n);
        commands = fz_new_buffer(ctx, 128);
        for (int i = 0; i < n; i++) {
            if (cells[i]) {
                PlaceSheetCell(ctx, dest, map, src, objects, commands, cells[i], i, sheet);
            }
        }
        page = pdf_add_page(ctx, dest, {0, 0, sheet.size.dx, sheet.size.dy}, 0, res, commands);
        pdf_insert_page(ctx, dest, -1, page);
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, res);
        pdf_drop_obj(ctx, page);
        fz_drop_buffer(ctx, commands);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

bool EngineMupdfImpose(const PdfMergeSource& source, const Vec<int>& cells, const PdfSheetLayout& sheet, Str destPath) {
    int perSheet = sheet.poster ? 1 : sheet.columns * sheet.rows;
    if (perSheet < 1 || !len(cells) || len(cells) % perSheet != 0 || path::IsSame(destPath, source.path)) {
        return false;
    }
    fz_context* ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    if (!ctx) {
        return false;
    }
    pdf_document* src = nullptr;
    pdf_document* dest = nullptr;
    pdf_graft_map* map = nullptr;
    bool ok = false;
    fz_var(src);
    fz_var(dest);
    fz_var(map);
    fz_var(ok);
    fz_try(ctx) {
        src = OpenPdfForMerge(ctx, source);
        pdf_bake_document(ctx, src, 1, 1);
        dest = pdf_create_document(ctx);
        map = pdf_new_graft_map(ctx, dest);
        for (int i = 0; i < len(cells); i += perSheet) {
            if (sheet.poster) {
                AddPoster(ctx, dest, map, src, cells[i], sheet);
            } else {
                AddSheet(ctx, dest, map, src, &cells[i], sheet);
            }
        }
        pdf_write_options opts = gPdfDefaultWriteOptions;
        opts.do_compress = 1;
        pdf_save_document(ctx, dest, CStrTemp(destPath), &opts);
        ok = true;
    }
    fz_always(ctx) {
        pdf_drop_graft_map(ctx, map);
        pdf_drop_document(ctx, dest);
        pdf_drop_document(ctx, src);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    fz_drop_context(ctx);
    return ok;
}

// Keep the base page object, so references from links, outlines and form fields
// still point at it. Map its annotations through the two displayed page sizes.
static AdjustedPdfPage ReplacePageContents(fz_context* ctx, pdf_document* base, pdf_obj* page, pdf_obj* revised,
                                           pdf_graft_map* map) {
    fz_rect oldBox{}, newBox{};
    fz_matrix oldCtm{}, newCtm{};
    pdf_page_obj_transform(ctx, page, &oldBox, &oldCtm);
    pdf_page_obj_transform(ctx, revised, &newBox, &newCtm);
    fz_rect before = fz_transform_rect(oldBox, oldCtm);
    fz_rect after = fz_transform_rect(newBox, newCtm);
    float sx = (after.x1 - after.x0) / (before.x1 - before.x0);
    float sy = (after.y1 - after.y0) / (before.y1 - before.y0);
    if (!isfinite(sx) || !isfinite(sy) || sx <= 0 || sy <= 0) {
        fz_throw(ctx, FZ_ERROR_ARGUMENT, "invalid replacement page size");
    }
    fz_matrix transform = fz_concat(fz_concat(oldCtm, fz_scale(sx, sy)), fz_invert_matrix(newCtm));
    // Explicit defaults prevent the old page tree's inherited boxes, rotation
    // and resources from being applied to the new content.
    for (auto* key : {PDF_NAME(Contents), PDF_NAME(Group), PDF_NAME(UserUnit)}) {
        if (auto* obj = pdf_dict_get(ctx, revised, key)) {
            pdf_dict_put_drop(ctx, page, key, pdf_graft_mapped_object(ctx, map, obj));
        } else {
            pdf_dict_del(ctx, page, key);
        }
    }
    auto* resources = pdf_dict_get_inheritable(ctx, revised, PDF_NAME(Resources));
    pdf_dict_put_drop(ctx, page, PDF_NAME(Resources),
                      resources ? pdf_graft_mapped_object(ctx, map, resources) : pdf_new_dict(ctx, base, 1));
    auto* rotate = pdf_dict_get_inheritable(ctx, revised, PDF_NAME(Rotate));
    pdf_dict_put_int(ctx, page, PDF_NAME(Rotate), pdf_to_int(ctx, rotate));
    for (auto* key : {PDF_NAME(MediaBox), PDF_NAME(CropBox), PDF_NAME(BleedBox), PDF_NAME(TrimBox), PDF_NAME(ArtBox)}) {
        auto* box = pdf_dict_get_inheritable(ctx, revised, key);
        pdf_dict_put_rect(ctx, page, key, box ? pdf_to_rect(ctx, box) : newBox);
    }
    return TransformPageAnnotations(ctx, base, page, transform, oldBox);
}

bool EngineMupdfReplacePages(const PdfMergeSource& base, const PdfMergeSource& revised, const Vec<PdfReplacement>& plan,
                             Str destPath) {
    if (!len(plan) || path::IsSame(base.path, destPath) || path::IsSame(revised.path, destPath)) {
        return false;
    }
    fz_context* ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    if (!ctx) {
        return false;
    }
    pdf_document* doc = nullptr;
    pdf_document* src = nullptr;
    pdf_graft_map* map = nullptr;
    Vec<AdjustedPdfPage> adjusted;
    bool ok = false;
    fz_var(doc);
    fz_var(src);
    fz_var(map);
    fz_var(adjusted);
    fz_var(ok);
    fz_try(ctx) {
        doc = OpenPdfForMerge(ctx, base);
        src = OpenPdfForMerge(ctx, revised);
        pdf_bake_document(ctx, src, 1, 1);
        map = pdf_new_graft_map(ctx, doc);
        for (auto& item : plan) {
            auto* incoming = pdf_lookup_page_obj(ctx, src, item.revisedPage - 1);
            if (!item.basePage) {
                pdf_graft_mapped_page(ctx, map, -1, src, item.revisedPage - 1);
                int index = pdf_count_pages(ctx, doc) - 1;
                if (auto* group = pdf_dict_get(ctx, incoming, PDF_NAME(Group))) {
                    pdf_dict_put_drop(ctx, pdf_lookup_page_obj(ctx, doc, index), PDF_NAME(Group),
                                      pdf_graft_mapped_object(ctx, map, group));
                }
                pdf_set_page_labels(ctx, doc, index, PDF_PAGE_LABEL_NONE, CStrTemp(item.label), 1);
                continue;
            }
            auto* target = pdf_lookup_page_obj(ctx, doc, item.basePage - 1);
            auto result = ReplacePageContents(ctx, doc, target, incoming, map);
            VecAppend(adjusted, result);
        }
        if (len(adjusted)) {
            AdjustPdfDestinations(ctx, doc, adjusted);
        }
        pdf_write_options opts = gPdfDefaultWriteOptions;
        opts.do_compress = 1;
        opts.do_garbage = 3;
        opts.do_incremental = 0;
        pdf_save_document(ctx, doc, CStrTemp(destPath), &opts);
        ok = true;
    }
    fz_always(ctx) {
        pdf_drop_graft_map(ctx, map);
        pdf_drop_document(ctx, doc);
        pdf_drop_document(ctx, src);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    fz_drop_context(ctx);
    return ok;
}

#if !OS_WASM
// Leptonica allows one recognition context at a time.
static Mutex gOcrLock;

static bool FillOcrOptions(fz_pdfocr_options& options, Str language, Str tessdata) {
    if (!len(language) || len(language) >= dimofi(options.language) || len(tessdata) >= dimofi(options.datadir)) {
        return false;
    }
    str::BufSet(Str(options.language, dimofi(options.language)), language);
    str::BufSet(Str(options.datadir, dimofi(options.datadir)), tessdata);
    options.text_only = 1;
    return true;
}

static void WriteOcrBitmap(fz_context* ctx, fz_pixmap* pix, fz_band_writer* writer, int dpi) {
    fz_set_pixmap_resolution(ctx, pix, dpi, dpi);
    fz_write_header(ctx, writer, pix->w, pix->h, pix->n, pix->alpha, dpi, dpi, 0, pix->colorspace, nullptr);
    fz_write_band(ctx, writer, pix->stride, pix->h, pix->samples);
}

static void GrayOcrPixels(const Pixmap* px, u8* pixels, int stride) {
    for (int y = 0; y < px->height; y++) {
        const u8* src = px->data + (size_t)y * px->stride;
        u8* dst = pixels + (size_t)y * stride;
        for (int x = 0; x < px->width; x++, src += 4) {
            dst[x] = (u8)((29 * src[0] + 150 * src[1] + 77 * src[2] + 128) >> 8);
        }
    }
}

static bool RecognizeNativeText(const fz_pixmap* px, NativeOcr* native, Str& text) {
    OcrResult result;
    if (!native->Recognize({px->samples, px->w, px->h, (int)px->stride}, result, nullptr)) {
        return false;
    }
    Str parsed = ToStr(result.text);
    str::TrimWs(parsed);
    text = str::Dup(parsed);
    return true;
}

static fz_matrix RotateOcrImage(fz_context* ctx, fz_pixmap** pix, float angle, int maxSide) {
    auto* src = *pix;
    fz_matrix transform = fz_rotate(angle);
    auto rect = fz_make_rect(0, 0, (float)src->w, (float)src->h);
    fz_rect rotated = fz_transform_rect(rect, transform);
    float side = std::max(rotated.x1 - rotated.x0, rotated.y1 - rotated.y0);
    if (side > maxSide - 1) {
        float scale = (maxSide - 1) / side;
        transform = fz_concat(transform, fz_scale(scale, scale));
    }
    fz_irect box = fz_round_rect(fz_transform_rect(rect, transform));
    transform = fz_concat(transform, fz_translate(-(float)box.x0, -(float)box.y0));
    fz_matrix paint = fz_concat(fz_scale((float)src->w, (float)src->h), transform);
    fz_pixmap* dst = nullptr;
    fz_image* image = nullptr;
    fz_device* device = nullptr;
    fz_var(dst);
    fz_var(image);
    fz_var(device);
    fz_try(ctx) {
        dst = fz_new_pixmap(ctx, fz_device_gray(ctx), box.x1 - box.x0, box.y1 - box.y0, nullptr, 0);
        fz_clear_pixmap_with_value(ctx, dst, 255);
        image = fz_new_image_from_pixmap(ctx, src, nullptr);
        device = fz_new_draw_device(ctx, fz_identity, dst);
        fz_fill_image(ctx, device, image, paint, 1, fz_default_color_params);
        fz_close_device(ctx, device);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, device);
        fz_drop_image(ctx, image);
    }
    fz_catch(ctx) {
        fz_drop_pixmap(ctx, dst);
        fz_rethrow(ctx);
    }
    fz_drop_pixmap(ctx, src);
    *pix = dst;
    return transform;
}

static float DetectOcrRotation(fz_context* ctx, fz_pixmap* pix, bool locked, bool allocatorActive) {
    if (!locked) {
        gOcrLock.Lock();
    }
    float rotation = 0;
    fz_var(rotation);
    fz_try(ctx) {
        rotation = sumatra_ocr_rotation(ctx, pix, allocatorActive ? 1 : 0);
    }
    fz_always(ctx) {
        if (!locked) {
            gOcrLock.Unlock();
        }
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
    return rotation;
}

static int OcrGrayPercentile(const int (&histogram)[256], int samples, int perThousand) {
    int target = (int)(((i64)samples * perThousand + 999) / 1000);
    for (int shade = 0; shade < dimofi(histogram); ++shade) {
        target -= histogram[shade];
        if (target <= 0) {
            return shade;
        }
    }
    return 255;
}

static void NormalizeOcrGray(fz_pixmap* pix) {
    int shades[256]{};
    int samples = 0;
    constexpr int kSampleShortSide = 256;
    int step = std::max(1, std::min(pix->w, pix->h) / kSampleShortSide);
    for (int y = step / 2; y < pix->h; y += step) {
        const u8* row = pix->samples + (size_t)y * pix->stride;
        for (int x = step / 2; x < pix->w; x += step) {
            shades[row[x]]++;
            samples++;
        }
    }
    if (samples < 64) {
        return;
    }

    constexpr int kInkTail = 5; // Ignore the outer 0.5% of samples at each end.
    int dark = OcrGrayPercentile(shades, samples, kInkTail);
    int background = OcrGrayPercentile(shades, samples, 500);
    int light = OcrGrayPercentile(shades, samples, 1000 - kInkTail);
    int brightTail = light - background;
    constexpr int kDarkPaper = 112;
    constexpr int kMinInvertedInk = 8;
    bool invert = background < kDarkPaper && brightTail >= kMinInvertedInk && brightTail > 2 * (background - dark);

    int low = invert ? 255 - light : dark;
    int high = invert ? 255 - dark : light;
    int range = high - low;
    constexpr int kMinContrast = 6;
    constexpr int kGoodContrast = 160;
    bool stretch = range >= kMinContrast && range < kGoodContrast;
    if (!invert && !stretch) {
        return;
    }

    u8 levels[256];
    for (int shade = 0; shade < dimofi(levels); ++shade) {
        int value = invert ? 255 - shade : shade;
        levels[shade] = (u8)(stretch ? std::clamp((value - low) * 255 / range, 0, 255) : value);
    }
    for (int y = 0; y < pix->h; ++y) {
        u8* row = pix->samples + (size_t)y * pix->stride;
        for (int x = 0; x < pix->w; ++x) {
            row[x] = levels[row[x]];
        }
    }
    if (invert) {
        logf("OCR image: inverted light text\n");
    }
    if (stretch) {
        logf("OCR image: normalized contrast\n");
    }
}

// Returns the mapping from OCR page points back to the original raster's page points.
static fz_matrix PrepOcrPixmap(fz_context* ctx, fz_pixmap** pix, int dpi, int maxSide, bool locked,
                               bool allocatorActive) {
    NormalizeOcrGray(*pix);
    fz_matrix transform = fz_identity;
    float rotation = DetectOcrRotation(ctx, *pix, locked, allocatorActive);
    logf("OCR correction %.2f on %d x %d at %d dpi\n", rotation, (*pix)->w, (*pix)->h, dpi);
    if (rotation) {
        transform = RotateOcrImage(ctx, pix, rotation, maxSide);
    }
    constexpr float kPtsPerInch = 72.f;
    return fz_concat(fz_concat(fz_scale(dpi / kPtsPerInch, dpi / kPtsPerInch), fz_invert_matrix(transform)),
                     fz_scale(kPtsPerInch / dpi, kPtsPerInch / dpi));
}

struct NativeOcrPage {
    NativeOcr* engine;
    AtomicInt* cancelled;
};

static int RecognizeOcrPage(fz_context* ctx, void* arg, const fz_pixmap* pix, int width, fz_pdfocr_word_fn* emit,
                            void* emitArg);
static int CancelPdfOcr(fz_context*, void* arg, int, int);

static bool RecognizeBitmapText(const Pixmap* px, const OcrEngine& ocr, Str* flat, PageText* positioned,
                                AtomicInt* cancelled) {
    if (!px || px->format != PixmapFormat::BGRA8) {
        return false;
    }
    fz_pdfocr_options options{};
    if (!ocr.native && !FillOcrOptions(options, ocr.language, ocr.dataDir)) {
        return false;
    }
    options.text_only = 1;
    if (!ocr.native) {
        gOcrLock.Lock();
    }
    defer {
        if (!ocr.native) {
            gOcrLock.Unlock();
        }
    };
    auto* ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    if (!ctx) {
        return false;
    }
    fz_pixmap* pix = nullptr;
    fz_band_writer* writer = nullptr;
    fz_buffer* pdf = nullptr;
    fz_buffer* result = nullptr;
    fz_output* out = nullptr;
    fz_stream* stream = nullptr;
    pdf_document* doc = nullptr;
    pdf_page* page = nullptr;
    fz_stext_page* stext = nullptr;
    NativeOcrPage nativePage{ocr.native, cancelled};
    bool ok = false;
    fz_var(pix);
    fz_var(writer);
    fz_var(pdf);
    fz_var(result);
    fz_var(out);
    fz_var(stream);
    fz_var(doc);
    fz_var(page);
    fz_var(stext);
    fz_var(ok);
    fz_try(ctx) {
        pix = fz_new_pixmap(ctx, fz_device_gray(ctx), px->width, px->height, nullptr, 0);
        GrayOcrPixels(px, pix->samples, (int)pix->stride);
        int dpi = (int)px->xres;
        auto restore = PrepOcrPixmap(ctx, &pix, dpi, ocr.MaxSide(), !ocr.native, false);
        if (ocr.native && flat) {
            ok = RecognizeNativeText(pix, ocr.native, *flat);
        } else {
            pdf = fz_new_buffer(ctx, 8192);
            out = fz_new_output_with_buffer(ctx, pdf);
            writer = fz_new_pdfocr_band_writer_with_recognizer(ctx, out, &options,
                                                               ocr.native ? RecognizeOcrPage : nullptr, &nativePage);
            if (cancelled) {
                fz_pdfocr_band_writer_set_progress(ctx, writer, CancelPdfOcr, &cancelled);
            }
            WriteOcrBitmap(ctx, pix, writer, dpi);
            fz_close_band_writer(ctx, writer);
            fz_close_output(ctx, out);
            stream = fz_open_buffer(ctx, pdf);
            doc = pdf_open_document_with_stream(ctx, stream);
            page = pdf_load_page(ctx, doc, 0);
            if (positioned) {
                fz_stext_options opts = NewTextPageOptions();
                stext = fz_new_stext_page_from_page(ctx, (fz_page*)page, &opts);
                positioned->text = FzTextPageToUtf8(stext, &positioned->coords, &positioned->quads, &restore);
                positioned->nCodepoints = Utf8CodepointCount(positioned->text);
            } else {
                result = fz_new_buffer_from_page(ctx, (fz_page*)page, nullptr);
                u8* data = nullptr;
                size_t size = fz_buffer_storage(ctx, result, &data);
                Str view((char*)data, (int)size);
                str::TrimWs(view);
                *flat = str::Dup(view);
            }
            ok = true;
        }
    }
    fz_always(ctx) {
        fz_drop_stext_page(ctx, stext);
        fz_drop_buffer(ctx, result);
        fz_drop_page(ctx, (fz_page*)page);
        pdf_drop_document(ctx, doc);
        fz_drop_stream(ctx, stream);
        fz_drop_band_writer(ctx, writer);
        fz_drop_output(ctx, out);
        fz_drop_buffer(ctx, pdf);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        logf("RecognizeBitmapText: %s\n", Str(fz_caught_message(ctx)));
    }
    fz_drop_context(ctx);
    return ok;
}

bool RecognizeScanText(const Pixmap* px, const OcrEngine& ocr, Str& text) {
    return RecognizeBitmapText(px, ocr, &text, nullptr, nullptr);
}

bool RecognizePageBitmap(const Pixmap* px, const OcrEngine& ocr, PageText& text, AtomicInt* cancelled) {
    return RecognizeBitmapText(px, ocr, nullptr, &text, cancelled);
}

struct PdfOcrTextInfo {
    Vec<fz_rect> visible;
    RectF scan;
    bool invisible = false;
};

static bool HasPdfText(fz_context* ctx, pdf_page* page, PdfOcrTextInfo* info = nullptr) {
    fz_stext_options opts{};
    opts.flags = FZ_STEXT_CLIP;
    if (info) {
        opts.flags |= FZ_STEXT_IGNORE_ACTUALTEXT | FZ_STEXT_PRESERVE_IMAGES;
    }
    auto pageBox = pdf_bound_page(ctx, page, FZ_CROP_BOX);
    auto* text = fz_new_stext_page(ctx, pageBox);
    fz_device* device = nullptr;
    fz_var(device);
    fz_try(ctx) {
        device = fz_new_stext_device(ctx, text, &opts);
        pdf_run_page_contents(ctx, page, device, fz_identity, nullptr);
        fz_close_device(ctx, device);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, device);
    }
    fz_catch(ctx) {
        fz_drop_stext_page(ctx, text);
        fz_rethrow(ctx);
    }
    bool found = false;
    float imageArea = 0;
    RectF bounds = ToRectF(pageBox);
    for (auto* block = text->first_block; block && (info || !found); block = block->next) {
        if (info && block->type == FZ_STEXT_BLOCK_IMAGE) {
            RectF image = ToRectF(block->bbox).Intersect(bounds);
            if (!image.IsEmpty()) {
                info->scan = info->scan.Union(image);
                imageArea += image.dx * image.dy;
            }
        }
        if (block->type != FZ_STEXT_BLOCK_TEXT) {
            continue;
        }
        for (auto* line = block->u.t.first_line; line && (info || !found); line = line->next) {
            for (auto* ch = line->first_char; ch; ch = ch->next) {
                if (ch->c <= ' ') {
                    continue;
                }
                found |= ch->c != 0xfffd;
                if (!info) {
                    if (!found) {
                        continue;
                    }
                    break;
                }
                if (ch->flags & (FZ_STEXT_FILLED | FZ_STEXT_STROKED | FZ_STEXT_CLIPPED)) {
                    VecAppend(info->visible, fz_rect_from_quad(ch->quad));
                } else {
                    info->invisible = true;
                }
            }
        }
    }
    constexpr float kMinScanFraction = 0.10f;
    if (info && std::min(imageArea, info->scan.dx * info->scan.dy) < kMinScanFraction * bounds.dx * bounds.dy) {
        info->scan = {};
    }
    fz_drop_stext_page(ctx, text);
    return found;
}

RectF EngineMupdfScanArea(EngineBase* engine, int pageNo) {
    auto* e = AsEngineMupdf(engine);
    if (!e || !EngineMupdfIsPdf(e)) {
        return {};
    }
    PageRenderScope scope(e);
    auto* info = GetFzPageInfoLocked(scope, e->LocationFromPageNo(pageNo), true, nullptr);
    if (!info) {
        return {};
    }
    ScopedRecursiveMutex docScope(&e->docLock);
    auto* ctx = e->Ctx();
    PdfOcrTextInfo text;
    fz_var(text);
    fz_try(ctx) {
        HasPdfText(ctx, (pdf_page*)info->page, &text);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return {};
    }
    return text.invisible ? RectF{} : text.scan;
}

// Keep existing visible text out of the raster passed to OCR to avoid duplicate glyphs.
static void MaskVisibleOcrText(fz_pixmap* pix, float zoom, const Vec<fz_rect>& visible) {
    auto scale = fz_scale(zoom, zoom);
    for (auto rect : visible) {
        auto box = fz_round_rect(fz_transform_rect(rect, scale));
        int left = std::clamp(box.x0 - pix->x, 0, pix->w);
        int right = std::clamp(box.x1 - pix->x, 0, pix->w);
        int top = std::clamp(box.y0 - pix->y, 0, pix->h);
        int bottom = std::clamp(box.y1 - pix->y, 0, pix->h);
        for (int y = top; y < bottom && left < right; y++) {
            memset(pix->samples + y * pix->stride + left, 255, right - left);
        }
    }
}

static fz_matrix WriteOcrPage(fz_context* ctx, pdf_page* page, fz_band_writer* writer, int maxSide, bool tessActive,
                              const PdfOcrTextInfo& text) {
    constexpr int kOcrDpi = 300;
    constexpr float kPointsPerInch = 72.f;
    fz_rect box = pdf_bound_page(ctx, page, FZ_CROP_BOX);
    float side = std::max(box.x1 - box.x0, box.y1 - box.y0);
    if (!(side > 0) || !isfinite(side) || side > maxSide * kPointsPerInch) {
        fz_throw(ctx, FZ_ERROR_LIMIT, "OCR page dimensions are out of range");
    }
    int dpi = (int)std::min((float)kOcrDpi, maxSide * kPointsPerInch / side);
    float zoom = dpi / kPointsPerInch;
    auto* pix = fz_new_pixmap_from_page_contents(ctx, (fz_page*)page, fz_scale(zoom, zoom), fz_device_gray(ctx), 0);
    fz_matrix restore = fz_identity;
    fz_var(pix);
    fz_var(restore);
    fz_try(ctx) {
        if (!text.invisible && len(text.visible) && !text.scan.IsEmpty()) {
            auto area = fz_round_rect(fz_transform_rect(ToFzRect(text.scan), fz_scale(zoom, zoom)));
            int left = std::clamp(area.x0 - pix->x, 0, pix->w);
            int right = std::clamp(area.x1 - pix->x, 0, pix->w);
            for (int y = 0; y < pix->h; y++) {
                auto* row = pix->samples + y * pix->stride;
                if (y + pix->y < area.y0 || y + pix->y >= area.y1) {
                    memset(row, 255, pix->w);
                } else {
                    memset(row, 255, left);
                    memset(row + right, 255, pix->w - right);
                }
            }
        }
        MaskVisibleOcrText(pix, zoom, text.visible);
        restore = PrepOcrPixmap(ctx, &pix, dpi, maxSide, tessActive, tessActive);
        WriteOcrBitmap(ctx, pix, writer, dpi);
    }
    fz_always(ctx) {
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
    return restore;
}

static int RemoveInvisibleGlyph(fz_context*, void*, int*, int, fz_matrix, fz_matrix, fz_rect, int mode, float, float) {
    constexpr int kInvisibleText = 3;
    return mode == kInvisibleText;
}

static void RemoveInvisibleOcr(fz_context* ctx, pdf_document* copy, int index) {
    pdf_sanitize_filter_options sanitize{};
    sanitize.text_filter = RemoveInvisibleGlyph;
    pdf_filter_factory filters[] = {{pdf_new_sanitize_filter, &sanitize}, {}};
    pdf_filter_options filter{};
    filter.filters = filters;
    filter.instance_forms = 1;
    auto* page = pdf_load_page(ctx, copy, index);
    fz_try(ctx) {
        pdf_filter_page_contents(ctx, copy, page, &filter);
    }
    fz_always(ctx) {
        fz_drop_page(ctx, (fz_page*)page);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

static bool AddOcrLayer(fz_context* ctx, pdf_document* copy, int index, pdf_page* layer, pdf_graft_map* map,
                        fz_matrix restore, PdfOcrText textMode) {
    if (!HasPdfText(ctx, layer)) {
        return false;
    }
    if (textMode == PdfOcrText::ReplaceInvisible) {
        RemoveInvisibleOcr(ctx, copy, index);
    }
    auto* target = pdf_lookup_page_obj(ctx, copy, index);
    auto* source = layer->obj;
    fz_rect box = pdf_to_rect(ctx, pdf_dict_get(ctx, source, PDF_NAME(MediaBox)));
    fz_matrix targetCtm{};
    pdf_page_obj_transform(ctx, target, nullptr, &targetCtm);
    // The writer's layer uses PDF coordinates. Align its top left with the
    // rotated CropBox that was rendered for recognition.
    fz_matrix place = fz_concat(fz_concat({1, 0, 0, -1, 0, box.y1}, restore), fz_invert_matrix(targetCtm));
    pdf_obj* resources = nullptr;
    pdf_obj* form = nullptr;
    pdf_obj* content = nullptr;
    fz_buffer* layerData = nullptr;
    fz_buffer* call = nullptr;
    fz_var(resources);
    fz_var(form);
    fz_var(content);
    fz_var(layerData);
    fz_var(call);
    fz_try(ctx) {
        resources = pdf_graft_mapped_object(ctx, map, pdf_dict_get(ctx, source, PDF_NAME(Resources)));
        layerData = pdf_load_stream(ctx, pdf_dict_get(ctx, source, PDF_NAME(Contents)));
        form = pdf_new_xobject(ctx, copy, box, place, resources, layerData);
        // Resource dictionaries can be shared across pages.
        auto* res = pdf_dict_get_inheritable(ctx, target, PDF_NAME(Resources));
        auto* resCopy = res ? pdf_copy_dict(ctx, res) : pdf_new_dict(ctx, copy, 1);
        pdf_dict_put_drop(ctx, target, PDF_NAME(Resources), resCopy);
        auto* objects = pdf_dict_get(ctx, resCopy, PDF_NAME(XObject));
        auto* objectsCopy = objects ? pdf_copy_dict(ctx, objects) : pdf_new_dict(ctx, copy, 1);
        pdf_dict_put_drop(ctx, resCopy, PDF_NAME(XObject), objectsCopy);
        TempStr name = StrL("SumatraOCR");
        for (int i = 1; pdf_dict_gets(ctx, objectsCopy, CStrTemp(name)); i++) {
            name = fmt("SumatraOCR%d", i);
        }
        pdf_dict_puts(ctx, objectsCopy, CStrTemp(name), form);
        TempStr command = fmt("q /%s Do Q\n", name);
        call = fz_new_buffer_from_copied_data(ctx, (const u8*)command.s, len(command));
        auto* old = pdf_dict_get(ctx, target, PDF_NAME(Contents));
        content = pdf_new_array(ctx, copy, 2);
        pdf_array_push_drop(ctx, content, pdf_add_stream(ctx, copy, call, nullptr, 0));
        if (pdf_is_array(ctx, old)) {
            for (int i = 0, n = pdf_array_len(ctx, old); i < n; i++) {
                pdf_array_push(ctx, content, pdf_array_get(ctx, old, i));
            }
        } else if (old) {
            pdf_array_push(ctx, content, old);
        }
        pdf_dict_put(ctx, target, PDF_NAME(Contents), content);
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, call);
        fz_drop_buffer(ctx, layerData);
        pdf_drop_obj(ctx, resources);
        pdf_drop_obj(ctx, form);
        pdf_drop_obj(ctx, content);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
    return true;
}

static int CancelPdfOcr(fz_context*, void* arg, int, int) {
    return AtomicIntGet(*(AtomicInt**)arg) != 0;
}

static void CheckPdfOcrCancel(fz_context* ctx, AtomicInt* cancelled) {
    if (AtomicIntGet(cancelled)) {
        fz_throw(ctx, FZ_ERROR_ABORT, "OCR cancelled");
    }
}

static pdf_document* SnapshotOcrPdf(fz_context* ctx, EngineMupdf* engine) {
    pdf_document* copy = nullptr;
    fz_var(copy);
    engine->docLock.Lock();
    fz_try(ctx) {
        copy = CopyPdfForPageEdit(ctx, engine->pdfdoc);
    }
    fz_always(ctx) {
        engine->docLock.Unlock();
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
    return copy;
}

static int RecognizeOcrPage(fz_context* ctx, void* arg, const fz_pixmap* pix, int width, fz_pdfocr_word_fn* emit,
                            void* emitArg) {
    auto* page = (NativeOcrPage*)arg;
    auto* result = new OcrResult();
    bool ok = page->engine->Recognize({pix->samples, width, pix->h, (int)pix->stride}, *result, page->cancelled);
    fz_try(ctx) {
        if (ok) {
            for (int i = 0; i < len(result->boxes); i++) {
                Rect box = result->boxes[i];
                int coords[] = {box.x, box.y, box.Right(), box.Bottom()};
                emit(ctx, emitArg, result->words.At(i).s, coords);
            }
        }
    }
    fz_always(ctx) {
        delete result;
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
    return ok;
}

PdfOcrResult SaveSearchablePdf(EngineBase* engine, const Vec<int>& pages, const OcrEngine& ocr, PdfOcrText textMode,
                               Str destPath, AtomicInt* cancelled, const Func1<int>& onProgress) {
    fz_pdfocr_options options{};
    auto* e = AsEngineMupdf(engine);
    if (!e || !EngineMupdfIsPdf(engine) || !len(pages) || !len(destPath) || path::IsSame(destPath, e->FilePath()) ||
        (!ocr.native && !FillOcrOptions(options, ocr.language, ocr.dataDir))) {
        return PdfOcrResult::Failed;
    }
    options.text_only = 1;
    if (!ocr.native) {
        gOcrLock.Lock();
    }
    defer {
        if (!ocr.native) {
            gOcrLock.Unlock();
        }
    };
    if (AtomicIntGet(cancelled)) {
        return PdfOcrResult::Cancelled;
    }
    auto* ctx = fz_clone_context(e->Ctx());
    if (!ctx) {
        return PdfOcrResult::Failed;
    }
    static AtomicInt nextTempId = 0;
    TempStr tmpPath =
        MakeUniqueFilePathTemp(fmt("%s.ocr.%llu.%d.tmp", destPath, GetCurrProcessId(), AtomicIntAdd(&nextTempId, 1)));
    pdf_document* copy = nullptr;
    pdf_document* layerDoc = nullptr;
    pdf_page* page = nullptr;
    fz_band_writer* writer = nullptr;
    fz_output* out = nullptr;
    fz_buffer* buf = nullptr;
    fz_stream* stream = nullptr;
    pdf_graft_map* map = nullptr;
    struct OcrLayer {
        int page;
        fz_matrix restore;
        PdfOcrText textMode;
    };
    Vec<OcrLayer> recognized;
    PdfOcrTextInfo textInfo;
    NativeOcrPage nativePage{ocr.native, cancelled};
    PdfOcrResult result = PdfOcrResult::NoText;
    fz_var(copy);
    fz_var(layerDoc);
    fz_var(page);
    fz_var(writer);
    fz_var(out);
    fz_var(buf);
    fz_var(stream);
    fz_var(map);
    fz_var(recognized);
    fz_var(textInfo);
    fz_var(result);
    fz_try(ctx) {
        copy = SnapshotOcrPdf(ctx, e);
        for (int i = 0; i < len(pages); i++) {
            CheckPdfOcrCancel(ctx, cancelled);
            onProgress.Call(i);
            page = pdf_load_page(ctx, copy, pages[i] - 1);
            VecReset(textInfo.visible);
            textInfo.scan = {};
            textInfo.invisible = false;
            bool hasText = HasPdfText(ctx, page, &textInfo);
            bool replace = textInfo.invisible && textMode == PdfOcrText::ReplaceInvisible;
            bool scan = !textInfo.invisible && !textInfo.scan.IsEmpty();
            if (replace || scan || (!hasText && !textInfo.invisible && !len(textInfo.visible))) {
                if (!writer) {
                    buf = fz_new_buffer(ctx, 8192);
                    out = fz_new_output_with_buffer(ctx, buf);
                    writer = fz_new_pdfocr_band_writer_with_recognizer(
                        ctx, out, &options, ocr.native ? RecognizeOcrPage : nullptr, &nativePage);
                    fz_pdfocr_band_writer_set_progress(ctx, writer, CancelPdfOcr, &cancelled);
                }
                auto restore = WriteOcrPage(ctx, page, writer, ocr.MaxSide(), !ocr.native, textInfo);
                auto mode = replace ? PdfOcrText::ReplaceInvisible : PdfOcrText::Keep;
                VecAppend(recognized, OcrLayer{pages[i] - 1, restore, mode});
            }
            fz_drop_page(ctx, (fz_page*)page);
            page = nullptr;
        }
        CheckPdfOcrCancel(ctx, cancelled);
        if (writer) {
            fz_close_band_writer(ctx, writer);
            fz_drop_band_writer(ctx, writer);
            writer = nullptr;
            fz_close_output(ctx, out);
            stream = fz_open_buffer(ctx, buf);
            layerDoc = pdf_open_document_with_stream(ctx, stream);
            map = pdf_new_graft_map(ctx, copy);
            int added = 0;
            for (int i = 0; i < len(recognized); i++) {
                CheckPdfOcrCancel(ctx, cancelled);
                page = pdf_load_page(ctx, layerDoc, i);
                auto& item = recognized[i];
                added += AddOcrLayer(ctx, copy, item.page, page, map, item.restore, item.textMode) ? 1 : 0;
                fz_drop_page(ctx, (fz_page*)page);
                page = nullptr;
            }
            if (added) {
                pdf_write_options opts = gPdfDefaultWriteOptions;
                opts.do_compress = 1;
                pdf_save_document(ctx, copy, CStrTemp(tmpPath), &opts);
                CheckPdfOcrCancel(ctx, cancelled);
                result = file::RenameReplace(destPath, tmpPath) ? PdfOcrResult::Saved : PdfOcrResult::Failed;
            }
        }
    }
    fz_always(ctx) {
        fz_drop_page(ctx, (fz_page*)page);
        pdf_drop_graft_map(ctx, map);
        pdf_drop_document(ctx, layerDoc);
        pdf_drop_document(ctx, copy);
        fz_drop_stream(ctx, stream);
        fz_drop_band_writer(ctx, writer);
        fz_drop_output(ctx, out);
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        result = AtomicIntGet(cancelled) ? PdfOcrResult::Cancelled : PdfOcrResult::Failed;
        if (result == PdfOcrResult::Failed) {
            logf("SaveSearchablePdf: '%s': %s\n", destPath, Str(fz_caught_message(ctx)));
        }
    }
    fz_drop_context(ctx);
    if (result != PdfOcrResult::Saved) {
        file::Delete(tmpPath);
    }
    if (result == PdfOcrResult::Cancelled) {
        logf("SaveSearchablePdf: cancelled\n");
    }
    return result;
}
#endif

#if OS_WASM
PdfOcrResult SaveSearchablePdf(EngineBase*, const Vec<int>&, const OcrEngine&, PdfOcrText, Str, AtomicInt*,
                               const Func1<int>&) {
    return PdfOcrResult::Failed;
}
#endif

// Write the pages, in order, to destPath, which must not be one of the sources.
// srcs[0] is the base: its pages keep annotations, links and bookmarks. Pages of
// the others are grafted, with annotations and form fields flattened (grafting
// copies only the content).
bool EngineMupdfMergePdfs(const Vec<PdfMergeSource>& srcs, const Vec<PdfMergePage>& pages, Str destPath) {
    int nPages = len(pages);
    if (len(srcs) == 0 || nPages == 0 || len(destPath) == 0) {
        return false;
    }
    Vec<u8> usedSources;
    VecAppendBlanks(usedSources, len(srcs));
    for (const PdfMergePage& page : pages) {
        if (page.src < 0 || page.src >= len(srcs)) {
            return false;
        }
        usedSources[page.src] = 1;
    }
    fz_context* ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    if (!ctx) {
        return false;
    }
    // index in the base document of each page of the result
    Vec<int> order;
    VecAppendBlanks(order, nPages);
    // a base page that is in the result again: grafted like another source's,
    // so each is a page object of its own (rotated on its own)
    Vec<u8> grafted;
    VecAppendBlanks(grafted, nPages);
    bool hasRepeated = false;
    Vec<u8> used;
    Vec<AdjustedPdfPage> adjusted;
    pdf_document* doc = nullptr;
    pdf_document* src = nullptr;
    pdf_graft_map* map = nullptr;
    bool ok = false;
    fz_var(doc);
    fz_var(src);
    fz_var(map);
    fz_var(ok);
    fz_try(ctx) {
        doc = OpenPdfForMerge(ctx, srcs[0]);
        int nBase = pdf_count_pages(ctx, doc);
        VecAppendBlanks(used, nBase);
        for (int i = 0; i < nPages; i++) {
            if (pages[i].src == 0) {
                if (pages[i].pageNo < 1 || pages[i].pageNo > nBase) {
                    fz_throw(ctx, FZ_ERROR_ARGUMENT, "no page %d", pages[i].pageNo);
                }
                order[i] = pages[i].pageNo - 1;
                if (used[order[i]]) {
                    grafted[i] = 1;
                    hasRepeated = true;
                }
                used[order[i]] = 1;
            } else {
                grafted[i] = 1;
            }
        }
        // the grafted pages go to the end, then into place below
        for (int s = hasRepeated ? 0 : 1; s < len(srcs); s++) {
            if (!usedSources[s]) {
                continue;
            }
            src = OpenPdfForMerge(ctx, srcs[s]);
            // in memory only: the file isn't changed
            pdf_bake_document(ctx, src, 1, 1);
            int nSrc = pdf_count_pages(ctx, src);
            map = pdf_new_graft_map(ctx, doc);
            for (int i = 0; i < nPages; i++) {
                if (pages[i].src != s || !grafted[i]) {
                    continue;
                }
                if (pages[i].pageNo < 1 || pages[i].pageNo > nSrc) {
                    fz_throw(ctx, FZ_ERROR_ARGUMENT, "no page %d", pages[i].pageNo);
                }
                order[i] = pdf_count_pages(ctx, doc);
                pdf_graft_mapped_page(ctx, map, -1, src, pages[i].pageNo - 1);
            }
            pdf_drop_graft_map(ctx, map);
            map = nullptr;
            pdf_drop_document(ctx, src);
            src = nullptr;
        }
        // drops the pages not in order and fixes bookmarks and links to them
        pdf_rearrange_pages(ctx, doc, nPages, order.els, PDF_CLEAN_STRUCTURE_KEEP);
        for (int i = 0; i < nPages; i++) {
            if (pages[i].rotation % 360 != 0) {
                RotatePdfPage(ctx, doc, i, pages[i].rotation);
            }
            auto adjustment = pages[i].adjustment;
            if (adjustment.angle != 0 || adjustment.flip != PdfPageFlip::None) {
                auto result = AdjustPdfPage(ctx, doc, i, adjustment);
                if (result.objectNo) {
                    VecAppend(adjusted, result);
                }
            }
        }
        if (len(adjusted)) {
            AdjustPdfDestinations(ctx, doc, adjusted);
        }

        pdf_write_options opts = gPdfDefaultWriteOptions;
        opts.do_compress = 1;
        // the dropped pages' objects
        opts.do_garbage = 3;
        pdf_save_document(ctx, doc, CStrTemp(destPath), &opts);
        ok = true;
    }
    fz_always(ctx) {
        pdf_drop_graft_map(ctx, map);
        pdf_drop_document(ctx, src);
        pdf_drop_document(ctx, doc);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        logf("EngineMupdfMergePdfs: saving '%s' failed: '%s'\n", destPath, Str(fz_caught_message(ctx)));
    }
    fz_drop_context(ctx);
    return ok;
}

// Step one operation back (or forward with UndoDir::Redo). Returns false if there was
// nothing to step to. The wrappers in removedOut are detached from the document
// already; the caller must take them out of the UI and delete them.
bool EngineUndoRedo(EngineBase* engine, UndoDir dir, Vec<Annotation*>& removedOut) {
    bool redo = dir == UndoDir::Redo;
    VecReset(removedOut);
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc) {
        return false;
    }
    bool can = EngineCanUndoRedo(engine, dir, EngineWait::Wait);
    if (!can) {
        return false;
    }
    auto* ctx = e->Ctx();
    bool ok = false;
    {
        ScopedRecursiveMutex docScope(&e->docLock);
        fz_try(ctx) {
            if (redo) {
                pdf_redo(ctx, e->pdfdoc);
            } else {
                pdf_undo(ctx, e->pdfdoc);
            }
            ok = true;
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            logf("EngineUndoRedo: pdf_%s() failed\n", redo ? StrL("redo") : StrL("undo"));
        }
    }
    if (!ok) {
        return false;
    }
    SyncPagesAfterUndoRedo(e, removedOut);
    return true;
}

// The journal knows exactly whether the document differs from the file, which
// the modifiedAnnotations flag can only approximate (it stays set after the
// change that set it is undone). Call after undo / redo.
void EngineMupdfRefreshModifiedState(EngineBase* engine) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->pdfdoc) {
        return;
    }
    int pos = EngineMupdfUndoPos(e, nullptr);
    if (pos < 0) {
        return;
    }
    e->modifiedAnnotations = (pos != e->savedUndoPos);
}

StyledPage::~StyledPage() {
    for (StyledSpan& s : spans) {
        str::Free(s.text);
    }
    for (StyledImage& i : images) {
        str::Free(i.png);
    }
}

// the pictures mupdf keeps in the structured text; a smaller one is an
// ornament or a rule, not worth a file
constexpr int kStyledImageMinPx = 24;

bool EngineMupdfGetStyledPage(EngineBase* engine, int pageNo, StyledPage& out, StyledImages images) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e) {
        return false;
    }
    PageRenderScope scope(e);
    FzPageInfo* pageInfo = GetFzPageInfoLocked(scope, e->LocationFromPageNo(pageNo), true, nullptr);
    if (!pageInfo || !pageInfo->page) {
        return false;
    }
    auto* ctx = e->Ctx();
    ScopedRecursiveMutex docScope(&e->docLock);
    fz_stext_page* stext = nullptr;
    fz_var(stext);
    // contents only: annotations and form fields aren't the document's text
    fz_stext_options opts = NewTextPageOptions(images != StyledImages::None ? FZ_STEXT_PRESERVE_IMAGES : 0);
    fz_try(ctx) {
        stext = NewStextPage(ctx, pageInfo->page, &opts, nullptr, StextRun::Contents);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    if (!stext) {
        return false;
    }
    out.mediabox = ToRectF(stext->mediabox);
    int blockNo = 0;
    int lineNo = 0;
    str::Builder run;
    for (fz_stext_block* b = stext->first_block; b; b = b->next, blockNo++) {
        if (b->type == FZ_STEXT_BLOCK_IMAGE) {
            fz_image* img = b->u.i.image;
            if (!img || img->w < kStyledImageMinPx || img->h < kStyledImageMinPx) {
                continue;
            }
            if (images == StyledImages::Bounds) {
                VecAppend(out.images, StyledImage{blockNo, ToRectF(b->bbox), {}});
                continue;
            }
            fz_buffer* buf = nullptr;
            fz_var(buf);
            fz_try(ctx) {
                buf = fz_new_buffer_from_image_as_png(ctx, img, fz_default_color_params);
                unsigned char* data = nullptr;
                size_t n = fz_buffer_storage(ctx, buf, &data);
                if (data && n > 0 && n <= (size_t)INT_MAX) {
                    StyledImage si;
                    si.block = blockNo;
                    si.box = ToRectF(b->bbox);
                    si.png = str::Dup(Str((char*)data, (int)n));
                    VecAppend(out.images, si);
                }
            }
            fz_always(ctx) {
                fz_drop_buffer(ctx, buf);
            }
            fz_catch(ctx) {
                fz_report_error(ctx);
            }
            continue;
        }
        if (b->type != FZ_STEXT_BLOCK_TEXT) {
            continue;
        }
        for (fz_stext_line* l = b->u.t.first_line; l; l = l->next, lineNo++) {
            StyledSpan cur;
            bool have = false;
            auto flush = [&]() {
                if (have && len(run) > 0) {
                    cur.text = str::Dup(ToStr(run));
                    VecAppend(out.spans, cur);
                }
                run.Reset();
                have = false;
            };
            float prevRight = 0;
            int prevC = ' ';
            for (fz_stext_char* ch = l->first_char; ch; ch = ch->next) {
                // a word gap the PDF has no space for (each word placed on its
                // own): the space goes with the text before it
                float gap = ch->quad.ll.x - prevRight;
                if (have && prevC != ' ' && ch->c != ' ' && gap > ch->size * 0.2f) {
                    run.AppendChar(' ');
                }
                // a gap wider than a few spaces starts a new span, so the
                // cells of a table row each have their box
                bool wideGap = have && gap > ch->size;
                prevRight = ch->quad.lr.x;
                prevC = ch->c;
                // an EPUB's bold without a bold face is drawn as fake bold
                fz_font_flags_t* ff = ch->font ? fz_font_flags(ch->font) : nullptr;
                bool bold = (ch->flags & FZ_STEXT_BOLD) != 0 || (ch->font && fz_font_is_bold(ctx, ch->font)) ||
                            (ff && ff->fake_bold);
                bool italic = (ch->font && fz_font_is_italic(ctx, ch->font)) || (ff && ff->fake_italic);
                bool mono = ch->font && fz_font_is_monospaced(ctx, ch->font);
                // one span per style; sizes within half a point are one style
                bool same = have && !wideGap && cur.bold == bold && cur.italic == italic && cur.mono == mono &&
                            fabsf(cur.size - ch->size) < 0.5f;
                if (!same) {
                    flush();
                    cur = StyledSpan();
                    cur.size = ch->size;
                    cur.bold = bold;
                    cur.italic = italic;
                    cur.mono = mono;
                    cur.block = blockNo;
                    cur.line = lineNo;
                    cur.lineBox = ToRectF(l->bbox);
                    cur.box = RectF();
                    have = true;
                }
                if (ch->c != ' ') {
                    RectF cb = ToRectF(fz_rect_from_quad(ch->quad));
                    cur.box = cur.box.IsEmpty() ? cb : cur.box.Union(cb);
                }
                char buf[8];
                int n = fz_runetochar(buf, ch->c);
                run.Append(Str(buf, n));
            }
            flush();
        }
    }
    fz_drop_stext_page(ctx, stext);
    return true;
}

// Office previews have a PDF backing document, but use the Office source identity.
bool EngineMupdfIsPdf(EngineBase* engine) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    return epdf && epdf->pdfdoc && !epdf->isOfficePreview;
}

bool EngineMupdfIsOfd(EngineBase* engine) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || e->pdfdoc || !e->_doc) {
        return false;
    }
    ScopedRecursiveMutex scope(&e->docLock);
    char format[16]{};
    fz_lookup_metadata(e->Ctx(), e->_doc, FZ_META_FORMAT, format, sizeof(format));
    return str::Eq(Str(format), StrL("OFD"));
}

static bool SaveWithWriter(EngineBase* engine, Str destPath, const Vec<int>* pages,
                           decltype(&fz_new_pdf_writer) newWriter) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->_doc) {
        return false;
    }
    fz_context* ctx = e->Ctx();
    ScopedMutex renderScope(&e->renderLock);
    ScopedRecursiveMutex scope(&e->docLock);
    fz_document_writer* writer = nullptr;
    fz_page* page = nullptr;
    bool ok = false;
    fz_var(writer);
    fz_var(page);
    fz_var(ok);
    fz_try(ctx) {
        writer = newWriter(ctx, CStrTemp(destPath), nullptr);
        int n = pages ? len(*pages) : fz_count_pages(ctx, e->_doc);
        for (int i = 0; i < n; i++) {
            page = fz_load_page(ctx, e->_doc, pages ? (*pages)[i] - 1 : i);
            fz_device* dev = fz_begin_page(ctx, writer, fz_bound_page(ctx, page));
            fz_run_page(ctx, page, dev, fz_identity, nullptr);
            fz_end_page(ctx, writer);
            fz_drop_page(ctx, page);
            page = nullptr;
        }
        fz_close_document_writer(ctx, writer);
        ok = true;
    }
    fz_always(ctx) {
        fz_drop_page(ctx, page);
        fz_drop_document_writer(ctx, writer);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        logf("SaveWithWriter: failed for '%s'\n", destPath);
    }
    return ok;
}

// Writes every page to a new PDF as vector content, keeping text and paths (OFD to PDF)
bool EngineMupdfSaveAsPdf(EngineBase* engine, Str destPath) {
    return SaveWithWriter(engine, destPath, nullptr, fz_new_pdf_writer);
}

bool EngineMupdfSaveAsDocx(EngineBase* engine, const Vec<int>& pages, Str destPath) {
    return SaveWithWriter(engine, destPath, &pages, fz_new_docx_writer);
}

bool EngineMupdfHasOfdSignatures(EngineBase* engine) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || e->pdfdoc || !e->_doc) {
        return false;
    }
    ScopedRecursiveMutex scope(&e->docLock);
    return ofd_count_signatures(e->Ctx(), e->_doc) > 0;
}

// Restyle a reflowable document with the current theme page colors and drop
// cached page display lists so the next render uses the new HTML. A chaptered
// doc lays chapter 1 out again and defers the rest; a
// single-chapter doc resizes its page-info vector to match the new count.
void EngineMupdf::ApplyReflowThemeCss() {
    if (!isReflowable || !_doc || ebookLayoutW <= 0 || ebookLayoutH <= 0) {
        return;
    }
#if !defined(SUMATRA_NG)
    // drop a count started against the layout we're about to throw away
#endif
    CancelBackgroundChapterLayout();
    Color pageBg;
    TempStr themeCss = ReflowDocumentThemeCssTemp(pageBg);
    TempStr fullCss = ebookUserCss;
    if (themeCss) {
        fullCss = fullCss ? str::JoinTemp(fullCss, themeCss) : themeCss;
    }
    const char* cssZ = fullCss ? CStrTemp(fullCss) : "";

    PageRenderScope scope(this);
    ScopedRecursiveMutex docScope(&docLock);

    fz_context* ctx = Ctx();
    if (!ctx) {
#if !defined(SUMATRA_NG)
        StartBackgroundChapterLayout();
#endif
        return;
    }
    ForEachPageInfo(this, [&scope, ctx](FzPageInfo* pi) {
        InvalidateFzPageAfterContentChange(scope, pi);
        if (pi->page) {
            fz_drop_page(ctx, pi->page);
            pi->page = nullptr;
        }
    });

    bool ok = false;
    fz_var(ok);
    fz_try(ctx) {
        fz_style_document(ctx, _doc, ebookPublisherCss, cssZ);
        ebookPageBg = pageBg;
        fz_layout_document(ctx, _doc, ebookLayoutW, ebookLayoutH, ebookLayoutEm);
        ok = true;
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    if (!ok) {
#if !defined(SUMATRA_NG)
        StartBackgroundChapterLayout();
#endif
        return;
    }

    if (HasChapters()) {
        chapters.Reset();
        LayOutChapter(1);
        SetPageCountFromChapters();
        logf("ApplyReflowThemeCss: chapters reset, chapter 1 -> %d pages\n", chapters.PageCount(1));
#if !defined(SUMATRA_NG)
        // caller syncs the view, then starts the background count. starting
        // here races that sync: flat page numbers move under SetScrollState
#endif
        return;
    }

    int n = pageCount;
    fz_try(ctx) {
        n = fz_count_pages(ctx, _doc);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    if (n < 1) {
        n = 1;
    }
    if (n == pageCount) {
        return;
    }
    logf("ApplyReflowThemeCss: page count %d -> %d\n", pageCount, n);
    Vec<FzPageInfo*>* v = chapterPages[0];
    RectF mbox = len(*v) > 0 ? (*v)[len(*v) - 1]->mediabox : RectF{};
    while (len(*v) < n) {
        int p = len(*v) + 1;
        auto* pi = New<FzPageInfo>(arena);
        pi->loc = {1, p};
        pi->pageNo = p;
        pi->mediabox = mbox;
        VecAppend(*v, pi);
    }
    while (len(*v) > n) {
        FzPageInfo* pi = (*v)[len(*v) - 1];
        pi->~FzPageInfo();
        VecRemoveLast(*v);
    }
    // EnsureChapterTable() (run by the next chapter-API call, e.g.
    // LayoutGeneration()) resyncs chapters[1] to pageCount and bumps the
    // generation so DisplayModel resyncs
    pageCount = n;
}

// Drop cached image-preservation rectangles when dark-mode
// options (theme, color mode, preserve toggle) change. Reflowable docs also
// restyle with the current theme CSS.
void EngineMupdfInvalidateDarkMode(EngineBase* engine) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    if (!epdf) {
        return;
    }
    epdf->ApplyReflowThemeCss();
    ScopedRecursiveMutex scope(&epdf->pagesLock);
    ForEachPageInfo(epdf, [](FzPageInfo* pi) { pi->ResetDarkMode(); });
}

// Toggle CAD/engineering-drawing line enhancement for this document
// (CmdToggleEngineeringDrawingEnhance); caller re-renders. Runs the detection
// pass lazily for documents loaded while the mode pref was "off".
// the state CmdToggleEngineeringDrawingEnhance would flip. Deliberately doesn't
// run detection - that takes the document locks - so before it has run this
// reads as off, which is what the toggle would flip away from anyway
// is CAD/engineering-drawing line enhancement in effect for this document?
bool EngineMupdfCadEnhanceActive(EngineBase* engine) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    return epdf && epdf->pdfdoc && epdf->CadEnhanceActive();
}

// toggle CAD/engineering-drawing line enhancement for this document
void EngineMupdfToggleCadEnhance(EngineBase* engine) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    if (!epdf || !epdf->pdfdoc) {
        return;
    }
    if (!epdf->cadDetectDone) {
        // lock order: renderLock before docLock (see EngineMupdf.h)
        ScopedMutex render(&epdf->renderLock);
        ScopedRecursiveMutex doc(&epdf->docLock);
        epdf->RunCadDetection();
    }
    epdf->ToggleCadEnhanceOverride();
}

bool EngineMupdfHasLayers(EngineBase* engine) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    return epdf && epdf->pdfdoc && epdf->layerCount > 0;
}

static void AppendLayerRow(Vec<PdfLayerRow*>& out, const char* text, int depth, PdfLayerKind kind, bool on,
                           bool locked) {
    auto* row = new PdfLayerRow();
    row->text = str::Dup(Str(text));
    row->depth = depth;
    row->kind = kind;
    row->on = on;
    row->locked = locked;
    VecAppend(out, row);
}

static PdfLayerKind LayerKindFromUi(pdf_layer_config_ui_type t) {
    switch (t) {
        case PDF_LAYER_UI_CHECKBOX:
            return PdfLayerKind::Checkbox;
        case PDF_LAYER_UI_RADIOBOX:
            return PdfLayerKind::Radio;
        default:
            return PdfLayerKind::Label;
    }
}

// The layers as the document lists them for the user (its /Order, with nesting,
// labels, radio groups and locked layers). A document without that list gets
// every layer, flat. Caller deletes the rows
void EngineMupdfGetLayerRows(EngineBase* engine, Vec<PdfLayerRow*>& out) {
    if (!EngineMupdfHasLayers(engine)) {
        return;
    }
    EngineMupdf* epdf = AsEngineMupdf(engine);
    auto* ctx = epdf->Ctx();
    ScopedRecursiveMutex doc(&epdf->docLock);
    fz_try(ctx) {
        int nUi = pdf_count_layer_config_ui(ctx, epdf->pdfdoc);
        for (int i = 0; i < nUi; i++) {
            pdf_layer_config_ui info{};
            pdf_layer_config_ui_info(ctx, epdf->pdfdoc, i, &info);
            AppendLayerRow(out, info.text, info.depth, LayerKindFromUi(info.type), info.selected, info.locked);
        }
        if (nUi == 0) {
            for (int i = 0; i < epdf->layerCount; i++) {
                const char* name = pdf_layer_name(ctx, epdf->pdfdoc, i);
                bool on = pdf_layer_is_enabled(ctx, epdf->pdfdoc, i);
                AppendLayerRow(out, name, 0, PdfLayerKind::Checkbox, on, false);
            }
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
}

// Turns a layer row on or off (a radio button turns the rest of its group off).
// Returns false if nothing changed, e.g. a label or a locked layer
bool EngineMupdfToggleLayerRow(EngineBase* engine, int row) {
    if (!EngineMupdfHasLayers(engine)) {
        return false;
    }
    EngineMupdf* epdf = AsEngineMupdf(engine);
    auto* ctx = epdf->Ctx();
    // lock order (see EngineMupdf.h): a render running a page reads the state
    ScopedRecursiveMutex pages(&epdf->pagesLock);
    ScopedMutex render(&epdf->renderLock);
    ScopedRecursiveMutex doc(&epdf->docLock);
    fz_try(ctx) {
        if (pdf_count_layer_config_ui(ctx, epdf->pdfdoc) > 0) {
            pdf_toggle_layer_config_ui(ctx, epdf->pdfdoc, row);
        } else {
            bool on = pdf_layer_is_enabled(ctx, epdf->pdfdoc, row);
            pdf_enable_layer(ctx, epdf->pdfdoc, row, !on);
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    TempStr states = LayerStatesTemp(epdf, doc);
    if (str::Eq(states, epdf->layerStates)) {
        return false;
    }
    str::ReplaceWithCopy(&epdf->layerStates, states);
    DropDisplayListsForLayers(epdf);
    return true;
}

// the layer state to save for the document, empty while it is as the document
// has it. Doesn't wait for a render
TempStr EngineMupdfChangedLayerStatesTemp(EngineBase* engine) {
    if (!EngineMupdfHasLayers(engine)) {
        return {};
    }
    EngineMupdf* epdf = AsEngineMupdf(engine);
    if (str::Eq(epdf->layerStates, epdf->layerStatesAtLoad)) {
        return {};
    }
    return str::DupTemp(epdf->layerStates);
}

// restores what EngineMupdfChangedLayerStatesTemp() returned; ignored if the
// document's layers changed since
void EngineMupdfSetLayerStates(EngineBase* engine, Str states) {
    if (!EngineMupdfHasLayers(engine)) {
        return;
    }
    EngineMupdf* epdf = AsEngineMupdf(engine);
    int n = len(states);
    if (n != epdf->layerCount || str::Eq(states, epdf->layerStates)) {
        return;
    }
    for (int i = 0; i < n; i++) {
        if (states.s[i] != '0' && states.s[i] != '1') {
            return;
        }
    }
    auto* ctx = epdf->Ctx();
    ScopedRecursiveMutex pages(&epdf->pagesLock);
    ScopedMutex render(&epdf->renderLock);
    ScopedRecursiveMutex doc(&epdf->docLock);
    fz_try(ctx) {
        for (int i = 0; i < n; i++) {
            pdf_enable_layer(ctx, epdf->pdfdoc, i, states.s[i] == '1');
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    str::ReplaceWithCopy(&epdf->layerStates, LayerStatesTemp(epdf, doc));
    DropDisplayListsForLayers(epdf);
}

// caller must free
// OFD attachments, numbered as in ofd_load_attachments()
static Str OfdLoadAttachment(EngineMupdf* e, int attachmentNo) {
    fz_context* ctx = e->Ctx();
    ScopedRecursiveMutex scope(&e->docLock);
    Str res;
    fz_buffer* buf = nullptr;
    fz_var(buf);
    fz_try(ctx) {
        buf = ofd_load_attachment(ctx, e->_doc, attachmentNo);
        if (buf) {
            res = str::Dup(Str((char*)buf->data, (int)buf->len));
        }
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return res;
}

Str EngineMupdfLoadAttachment(EngineBase* engine, int attachmentNo) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    if (!epdf->pdfdoc) {
        return epdf->_doc ? OfdLoadAttachment(epdf, attachmentNo) : Str{};
    }

    ScopedRecursiveMutex scope(&epdf->docLock);
    return PdfLoadAttachment(epdf->Ctx(), epdf->pdfdoc, attachmentNo);
}

Str EngineMupdfLoadAnnotAttachment(EngineBase* engine, int objNum) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    if (!epdf->pdfdoc) {
        return {};
    }
    ScopedRecursiveMutex scope(&epdf->docLock);
    return PdfLoadAnnotationAttachment(epdf->Ctx(), epdf->pdfdoc, objNum);
}

// caller must free. A file stored in the document's archive, e.g. an EPUB video (#6421)
static Str LoadArchiveEntry(EngineMupdf* e, Str name) {
    auto* ctx = e->Ctx();
    ScopedRecursiveMutex scope(&e->docLock);
    fz_archive* arch = fz_epub_narration_archive(e->_doc);
    fz_buffer* buf = nullptr;
    Str res;
    fz_var(buf);
    fz_var(res);
    fz_try(ctx) {
        if (arch) {
            buf = fz_read_archive_entry(ctx, arch, CStrTemp(name));
            u8* data = nullptr;
            size_t n = fz_buffer_storage(ctx, buf, &data);
            if (data && n > 0 && n <= (size_t)INT_MAX) {
                res = str::Dup(Str((char*)data, (int)n));
            }
        }
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        logf("LoadArchiveEntry: failed to read '%s'\n", name);
    }
    return res;
}

bool EngineMupdfIsEpub(EngineBase* engine) {
    auto* e = AsEngineMupdf(engine);
    return e && fz_epub_narration_archive(e->_doc);
}

RectF EngineMupdfEpubLinkPreview(EngineBase* engine, IPageDestination* dest) {
    if (dest->GetKind() != kindDestinationMupdf || !dest->loc.IsValid() || !EngineMupdfIsEpub(engine)) {
        return {};
    }
    auto* link = static_cast<PageDestinationMupdf*>(dest)->link;
    Str fragment = str::SliceFromChar(FzGetURL(link, nullptr), '#');
    if (len(fragment) <= 1) {
        return {};
    }
    Str id(fragment.s + 1, len(fragment) - 1);

    auto* e = AsEngineMupdf(engine);
    auto* ctx = e->Ctx();
    ScopedRecursiveMutex scope(&e->docLock);
    fz_rect rect{};
    bool found = false;
    fz_var(found);
    fz_try(ctx) {
        found = fz_epub_link_paragraph(ctx, e->_doc, dest->loc.chapter - 1, dest->loc.page - 1, CStrTemp(id), &rect);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return found ? ToRectF(rect) : RectF{};
}

static fz_buffer* ReadNarrationEntry(fz_context* ctx, fz_archive* zip, Str path, size_t limit) {
    fz_stream* stream = nullptr;
    fz_buffer* buf = nullptr;
    fz_var(stream);
    fz_var(buf);
    fz_try(ctx) {
        stream = fz_try_open_archive_entry(ctx, zip, CStrTemp(path));
        if (stream) {
            buf = fz_new_buffer(ctx, 4096);
            u8 block[8192];
            size_t total = 0;
            while (size_t n = fz_read(ctx, stream, block, sizeof(block))) {
                total += n;
                if (total > limit) {
                    fz_throw(ctx, FZ_ERROR_LIMIT, "EPUB narration resource too large");
                }
                fz_append_data(ctx, buf, block, n);
            }
        }
    }
    fz_always(ctx) {
        fz_drop_stream(ctx, stream);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        fz_drop_buffer(ctx, buf);
        buf = nullptr;
    }
    return buf;
}

static fz_xml* ReadNarrationXml(fz_context* ctx, fz_archive* zip, Str path) {
    constexpr size_t kMaxXmlBytes = 8 * 1024 * 1024;
    fz_buffer* buf = ReadNarrationEntry(ctx, zip, path, kMaxXmlBytes);
    if (!buf) {
        return nullptr;
    }
    fz_xml* xml = nullptr;
    fz_var(xml);
    fz_try(ctx) {
        xml = fz_parse_xml(ctx, buf, 0);
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return xml;
}

// Media Overlay parsing follows EPUB 3.3 and the SumatraPDF Plus implementation.
static Str DecodeNarrationUri(Str value, bool fragment) {
    str::Builder out;
    for (int i = 0; i < len(value); i++) {
        char c = value.s[i];
        if (c == '%') {
            if (i + 2 >= len(value)) {
                return {};
            }
            int hi = str::HexDigitVal(value.s[i + 1]);
            int lo = str::HexDigitVal(value.s[i + 2]);
            if (hi < 0 || lo < 0) {
                return {};
            }
            c = (char)((hi << 4) | lo);
            i += 2;
        }
        if ((u8)c < 32 || (!fragment && (c == '\\' || c == ':' || c == '#'))) {
            return {};
        }
        out.AppendChar(c);
    }
    return str::DupTemp(ToStr(out));
}

static Str NarrationPath(Str base, Str href, Str* fragment = nullptr) {
    if (len(href) == 0 || href.s[0] == '/' || str::ContainsChar(href, '?')) {
        return {};
    }
    int hash = 0;
    while (hash < len(href) && href.s[hash] != '#') {
        hash++;
    }
    if (hash < len(href) && fragment) {
        *fragment = DecodeNarrationUri(Str(href.s + hash + 1, len(href) - hash - 1), true);
        if (hash + 1 < len(href) && len(*fragment) == 0) {
            return {};
        }
    }
    if (hash == 0) {
        return base;
    }
    Str decoded = DecodeNarrationUri(Str(href.s, hash), false);
    if (len(decoded) == 0 || decoded.s[0] == '/') {
        return {};
    }

    int slash = len(base);
    while (slash > 0 && base.s[slash - 1] != '/') {
        slash--;
    }
    Str joined = str::JoinTemp(Str(base.s, slash), decoded);
    Vec<Str> parts;
    for (int start = 0, end = 0; end <= len(joined); end++) {
        if (end < len(joined) && joined.s[end] != '/') {
            continue;
        }
        Str part(joined.s + start, end - start);
        start = end + 1;
        if (len(part) == 0 || str::Eq(part, StrL("."))) {
            continue;
        }
        if (str::Eq(part, StrL(".."))) {
            if (len(parts) == 0) {
                return {};
            }
            VecRemoveLast(parts);
            continue;
        }
        VecAppend(parts, part);
    }
    str::Builder path;
    for (Str part : parts) {
        if (len(path) > 0) {
            path.AppendChar('/');
        }
        path.Append(part);
    }
    return str::DupTemp(ToStr(path));
}

static int NarrationDigits(const char*& p, double& number) {
    int digits = 0;
    while (*p >= '0' && *p <= '9') {
        number = number * 10 + (*p++ - '0');
        digits++;
    }
    return digits;
}

// SMIL full/partial clocks and timecounts. A negative result means invalid.
static double NarrationClock(const char* p, double missing) {
    if (!p) {
        return missing;
    }
    Str value(p);
    str::TrimWsBoth(value);
    p = CStrTemp(value);
    double fields[3] = {};
    int count = 0;
    int firstDigits = 0;
    for (;;) {
        int digits = NarrationDigits(p, fields[count]);
        if (!digits || (count > 0 && (digits != 2 || fields[count] >= 60))) {
            return -1;
        }
        if (count == 0) {
            firstDigits = digits;
        }
        count++;
        if (*p != ':') {
            break;
        }
        if (count == dimofi(fields)) {
            return -1;
        }
        p++;
    }
    if (count == 2 && (firstDigits != 2 || fields[0] >= 60)) {
        return -1;
    }
    double fraction = 0;
    if (*p == '.') {
        p++;
        const char* start = p;
        double scale = 0.1;
        while (*p >= '0' && *p <= '9') {
            fraction += (*p++ - '0') * scale;
            scale *= 0.1;
        }
        if (p == start) {
            return -1;
        }
    }
    double seconds = 0;
    for (int i = 0; i < count; i++) {
        seconds = seconds * 60 + fields[i];
    }
    seconds += fraction;
    if (count == 1 && str::Eq(Str(p), StrL("ms"))) {
        seconds /= 1000;
    } else if (count == 1 && str::Eq(Str(p), StrL("min"))) {
        seconds *= 60;
    } else if (count == 1 && str::Eq(Str(p), StrL("h"))) {
        seconds *= 3600;
    } else if (*p && (count != 1 || !str::Eq(Str(p), StrL("s")))) {
        return -1;
    }
    return seconds <= 1e9 ? seconds : -1;
}

static void LoadNarrationSmil(fz_context* ctx, fz_archive* zip, Str path, Str chapterPath, int chapter, Arena* arena,
                              Vec<EpubNarrationClip>& clips) {
    fz_xml* xml = ReadNarrationXml(ctx, zip, path);
    fz_xml* root = xml ? fz_xml_root(xml) : nullptr;
    fz_xml* body = fz_xml_find_down(fz_xml_find(root, "smil"), "body");
    constexpr int kMaxNarrationClips = 100000;
    for (auto* par = fz_xml_find_dfs_top(fz_xml_down(body), "par", nullptr, nullptr, body);
         par && len(clips) < kMaxNarrationClips; par = fz_xml_find_next_dfs_top(par, "par", nullptr, nullptr, body)) {
        AutoArenaSavepoint scratch;
        auto* text = fz_xml_find_down(par, "text");
        auto* audio = fz_xml_find_down(par, "audio");
        if (!text || !audio) {
            continue;
        }
        Str fragment;
        Str target = NarrationPath(path, Str(fz_xml_att(text, "src")), &fragment);
        Str sound = NarrationPath(path, Str(fz_xml_att(audio, "src")));
        const char* clipEnd = fz_xml_att(audio, "clipEnd");
        double begin = NarrationClock(fz_xml_att(audio, "clipBegin"), 0);
        double end = NarrationClock(clipEnd, -1);
        if (!str::Eq(target, chapterPath) || len(sound) == 0 || begin < 0 || (clipEnd && end <= begin)) {
            continue;
        }
        if (fragment) {
            target = str::JoinTemp(target, StrL("#"), fragment);
        }
        VecAppend(clips, EpubNarrationClip{str::Dup(arena, target), str::Dup(arena, sound), begin, end, chapter});
    }
    fz_drop_xml(ctx, xml);
}

void EngineMupdfLoadNarration(EngineBase* engine, Arena* arena, Vec<EpubNarrationClip>& clips) {
    if (!EngineMupdfIsEpub(engine)) {
        return;
    }
    auto* e = AsEngineMupdf(engine);
    ScopedRecursiveMutex scope(&e->docLock);
    fz_context* ctx = e->Ctx();
    fz_archive* zip = fz_epub_narration_archive(e->_doc);
    fz_xml* container = ReadNarrationXml(ctx, zip, StrL("META-INF/container.xml"));
    auto* root = container ? fz_xml_root(container) : nullptr;
    auto* files = fz_xml_find_down(fz_xml_find(root, "container"), "rootfiles");
    auto* file = fz_xml_find_down(files, "rootfile");
    Str packagePath = file ? NarrationPath({}, Str(fz_xml_att(file, "full-path"))) : Str{};
    fz_drop_xml(ctx, container);
    fz_xml* opf = packagePath ? ReadNarrationXml(ctx, zip, packagePath) : nullptr;
    auto* package = fz_xml_find(opf ? fz_xml_root(opf) : nullptr, "package");
    auto* manifest = fz_xml_find_down(package, "manifest");
    auto* spine = fz_xml_find_down(package, "spine");
    for (auto* ref = fz_xml_find_down(spine, "itemref"); ref; ref = fz_xml_find_next(ref, "itemref")) {
        if (fz_xml_att_eq(ref, "linear", "no")) {
            continue;
        }
        AutoArenaSavepoint scratch;
        const char* id = fz_xml_att(ref, "idref");
        auto* item = id ? fz_xml_find_down_match(manifest, "item", "id", id) : nullptr;
        const char* overlayId = item ? fz_xml_att(item, "media-overlay") : nullptr;
        auto* overlay = overlayId ? fz_xml_find_down_match(manifest, "item", "id", overlayId) : nullptr;
        if (!overlay || !fz_xml_att_eq(overlay, "media-type", "application/smil+xml")) {
            continue;
        }
        Str chapterPath = NarrationPath(packagePath, Str(fz_xml_att(item, "href")));
        Str smil = NarrationPath(packagePath, Str(fz_xml_att(overlay, "href")));
        int chapter = ResolveLinkChapterOnly(ctx, e->_doc, chapterPath);
        if (chapter > 0 && smil) {
            LoadNarrationSmil(ctx, zip, smil, chapterPath, chapter, arena, clips);
        }
    }
    fz_drop_xml(ctx, opf);
}

static Location FindNarrationTarget(EngineMupdf* e, Str target, RectF& dest) {
    auto* ctx = e->Ctx();
    fz_link_dest link{};
    link.loc = {-1, -1};
    fz_var(link);
    fz_try(ctx) {
        link = fz_resolve_link_dest(ctx, e->_doc, CStrTemp(target));
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    float zoom = 0;
    DestFromFzLinkDest(link, &dest, &zoom);
    return {link.loc.chapter + 1, link.loc.page + 1};
}

int EngineMupdfFindNarration(EngineBase* engine, const Vec<EpubNarrationClip>& clips, Location current, float y) {
    if (!current.IsValid()) {
        return -1;
    }
    auto* e = AsEngineMupdf(engine);
    ScopedRecursiveMutex scope(&e->docLock);
    int previous = -1;
    for (int i = 0; i < len(clips); i++) {
        const auto& clip = clips[i];
        if (clip.chapter < current.chapter) {
            continue;
        }
        if (clip.chapter > current.chapter) {
            return previous >= 0 ? previous : i;
        }
        RectF dest;
        Location target = FindNarrationTarget(e, clip.target, dest);
        if (!target.IsValid()) {
            continue;
        }
        if (target.page > current.page || (target.page == current.page && dest.y > y)) {
            return previous >= 0 ? previous : i;
        }
        previous = i;
    }
    return previous;
}

Location EngineMupdfNarrationPage(EngineBase* engine, Str target, RectF& dest, Vec<EpubNarrationRect>& rects) {
    auto* e = AsEngineMupdf(engine);
    auto* ctx = e->Ctx();
    Location loc;
    VecReset(rects);
    {
        ScopedRecursiveMutex scope(&e->docLock);
        loc = FindNarrationTarget(e, target, dest);
        Str fragment = str::SliceFromChar(target, '#');
        if (loc.IsValid() && len(fragment) > 1) {
            constexpr int kMaxFragmentRects = 128;
            fz_rect boxes[kMaxFragmentRects];
            int pages[kMaxFragmentRects];
            int count = 0;
            fz_var(count);
            fz_try(ctx) {
                Str id(fragment.s + 1, len(fragment) - 1);
                count = fz_epub_fragment_rects(ctx, e->_doc, loc.chapter - 1, CStrTemp(id), pages, boxes,
                                               kMaxFragmentRects);
            }
            fz_catch(ctx) {
                fz_report_error(ctx);
            }
            for (int i = 0; i < count; i++) {
                VecAppend(rects, EpubNarrationRect{{loc.chapter, pages[i] + 1}, ToRectF(boxes[i])});
            }
            if (len(rects) > 0) {
                loc = rects[0].loc;
            }
        }
    }
    if (loc.IsValid()) {
        e->LayOutChapter(loc.chapter);
        loc = e->ClampLocation(loc);
    }
    return loc;
}

Str EngineMupdfNarrationAudio(EngineBase* engine, Str path) {
    constexpr size_t kMaxAudioBytes = 128 * 1024 * 1024;
    auto* e = AsEngineMupdf(engine);
    ScopedRecursiveMutex scope(&e->docLock);
    auto* ctx = e->Ctx();
    fz_archive* zip = fz_epub_narration_archive(e->_doc);
    if (!zip) {
        return {};
    }
    fz_buffer* buf = ReadNarrationEntry(ctx, zip, path, kMaxAudioBytes);
    Str data;
    if (buf) {
        u8* bytes = nullptr;
        size_t size = fz_buffer_storage(ctx, buf, &bytes);
        data = str::Dup(Str((char*)bytes, (int)size));
        fz_drop_buffer(ctx, buf);
    }
    return data;
}

// caller must free. The file a kindDestinationLaunchEmbedded opens
Str EngineMupdfLoadEmbedded(EngineBase* engine, PageDestination* pd) {
    if (pd->embedObjNum > 0) {
        return EngineMupdfLoadAnnotAttachment(engine, pd->embedObjNum);
    }
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || len(pd->GetValue()) == 0) {
        return {};
    }
    return LoadArchiveEntry(e, pd->GetValue());
}

static Annotation* FindAnnotAtPos(const Vec<Annotation*>& annots, PointF pos, float padding,
                                  Annotation* preferred = nullptr) {
    Annotation* best = nullptr;
    float bestArea = 0;
    for (Annotation* annot : annots) {
        RectF hitBounds = annot->bounds;
        hitBounds.Inflate(padding, padding);
        if (!hitBounds.Contains(pos)) {
            continue;
        }
        if (annot == preferred) {
            return annot;
        }
        RectF bounds = annot->bounds;
        float area = bounds.dx * bounds.dy;
        if (!best || area < bestArea) {
            best = annot;
            bestArea = area;
        }
    }
    return best;
}

static FzPageInfo* GetPdfPageInfo(EngineMupdf* engine, int pageNo) {
    if (!engine || !engine->pdfdoc) {
        return nullptr;
    }
    return engine->GetFzPageInfoCanFail(pageNo);
}

Annotation* EngineGetAnnotationAtPos(EngineBase* engine, int pageNo, PointF pos, float padding,
                                     Annotation* preferredAnnot) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    FzPageInfo* pi = GetPdfPageInfo(epdf, pageNo);
    if (!pi) {
        return nullptr;
    }

    ScopedRecursiveMutex cs(&epdf->docLock);
    return FindAnnotAtPos(pi->annotations, pos, padding, preferredAnnot);
}

// Like EngineGetAnnotationAtPos but for form fields (widgets), which live
// in their own list. Returns the smallest widget containing pos, or null.
Annotation* EngineGetWidgetAtPos(EngineBase* engine, int pageNo, PointF pos) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    FzPageInfo* pi = GetPdfPageInfo(epdf, pageNo);
    if (!pi) {
        return nullptr;
    }
    ScopedRecursiveMutex cs(&epdf->docLock);
    return FindAnnotAtPos(pi->widgets, pos, 0);
}

// Next/previous editable (text/choice, non-read-only) widget on the same page
// as `cur`, wrapping around. Used for Tab / Shift+Tab navigation. Returns null
// if there's no other editable field. Does not hold docLock (calls helpers that
// take it), so it must not be called while docLock is held.
Annotation* EngineMupdfGetAdjacentWidget(EngineBase* engine, Annotation* cur, bool forward) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    if (!cur) {
        return nullptr;
    }
    FzPageInfo* pi = GetPdfPageInfo(epdf, cur->pageNo);
    if (!pi) {
        return nullptr;
    }
    Vec<Annotation*>& ws = pi->widgets;
    int n = len(ws);
    int idx = VecFind(ws, cur);
    if (n == 0 || idx < 0) {
        return nullptr;
    }
    // read type/flags via mupdf directly (this file is also compiled into
    // PdfPreview/PdfFilter, which don't link Annotation.cpp's GetWidget*)
    auto* ctx = epdf->Ctx();
    ScopedRecursiveMutex cs(&epdf->docLock);
    for (int step = 1; step <= n; step++) {
        int j = forward ? (idx + step) % n : (idx - step + n) % n;
        Annotation* w = ws[j];
        if (w == cur) {
            break;
        }
        int wt = PDF_WIDGET_TYPE_UNKNOWN;
        int flags = 0;
        fz_try(ctx) {
            wt = pdf_widget_type(ctx, w->pdfannot);
            flags = pdf_annot_field_flags(ctx, w->pdfannot);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
        }
        bool editable =
            (wt == PDF_WIDGET_TYPE_TEXT) || (wt == PDF_WIDGET_TYPE_COMBOBOX) || (wt == PDF_WIDGET_TYPE_LISTBOX);
        if (editable && !(flags & PDF_FIELD_IS_READ_ONLY)) {
            return w;
        }
    }
    return nullptr;
}

static bool FormFieldValueIsEmpty(int wt, const char* val) {
    if (!val || !val[0]) {
        return true;
    }
    if (wt == PDF_WIDGET_TYPE_CHECKBOX || wt == PDF_WIDGET_TYPE_RADIOBUTTON) {
        return str::Eq(Str(val), StrL("Off"));
    }
    return str::IsEmptyOrWhiteSpace(Str(val));
}

// Form-field widgets of pageNo, in page order. Loads the page if needed.
void EngineMupdfGetPageWidgets(EngineBase* engine, int pageNo, Vec<Annotation*>& out) {
    VecClear(out);
    EngineMupdf* epdf = AsEngineMupdf(engine);
    if (!epdf || !epdf->pdfdoc) {
        return;
    }
    // blocking: the try-lock lookup reports no widgets while another thread holds the page locks
    FzPageInfo* pi = epdf->GetFzPageInfo(pageNo, true);
    if (!pi) {
        return;
    }
    AutoUnlockRecursiveMutex cs(&epdf->docLock);
    for (Annotation* w : pi->widgets) {
        VecAppend(out, w);
    }
}

// Page-space rects of empty fillable fields on pageNo (issue #5966). skip is
// the field currently being edited, if any, so its overlay isn't double-tinted.
void EngineMupdfGetFormFieldHighlightRects(EngineBase* engine, int pageNo, Annotation* skip, Vec<RectF>& out) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    FzPageInfo* pi = GetPdfPageInfo(epdf, pageNo);
    if (!pi) {
        return;
    }
    auto* ctx = epdf->Ctx();
    ScopedRecursiveMutex cs(&epdf->docLock);
    for (Annotation* w : pi->widgets) {
        if (!w || w == skip || !w->pdfannot || w->bounds.IsEmpty()) {
            continue;
        }
        bool highlight = false;
        fz_try(ctx) {
            int aflags = pdf_annot_flags(ctx, w->pdfannot);
            int hidden = PDF_ANNOT_IS_HIDDEN | PDF_ANNOT_IS_NO_VIEW | PDF_ANNOT_IS_INVISIBLE;
            if (!(aflags & hidden)) {
                int flags = pdf_annot_field_flags(ctx, w->pdfannot);
                if (!(flags & PDF_FIELD_IS_READ_ONLY)) {
                    int wt = (int)pdf_widget_type(ctx, w->pdfannot);
                    if (wt == PDF_WIDGET_TYPE_SIGNATURE) {
                        highlight = !pdf_widget_is_signed(ctx, w->pdfannot);
                    } else if (wt == PDF_WIDGET_TYPE_TEXT || wt == PDF_WIDGET_TYPE_COMBOBOX ||
                               wt == PDF_WIDGET_TYPE_LISTBOX || wt == PDF_WIDGET_TYPE_CHECKBOX ||
                               wt == PDF_WIDGET_TYPE_RADIOBUTTON) {
                        highlight = FormFieldValueIsEmpty(wt, pdf_annot_field_value(ctx, w->pdfannot));
                    }
                }
            }
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            highlight = false;
        }
        if (highlight) {
            VecAppend(out, w->bounds);
        }
    }
}

// in a function so that we can set a breakpoint or add logging
// to easily trace all places that modify annotations
void MarkNotificationAsModified(EngineMupdf* e, Annotation* annot) {
    MarkNotificationAsModified(e, annot, AnnotationChange::Modify);
}

NO_INLINE void MarkNotificationAsModified(EngineMupdf* e, Annotation* annot, AnnotationChange change) {
    e->lastInk = {};
    e->modifiedAnnotations = true;
    if (!e->pdfdoc) {
        return;
    }
    StartLoadingFileBytes(e);
    int pageNo = annot->pageNo;
    ReportIf(pageNo < 1 || pageNo > e->pageCount);

    // EngineMupdf is the ultimate source of truth for Annotation* list
    // all other places only get references to Annotation* created
    // inside EngineMupdf.
    // It would be easier to re-create Annotation* list after each change
    // to annotations inside mupdf but we don't want loose the identity
    // so on add /remove we update the list manually
    // on change we assume Annotation* lives inside EngineMupdf
    ScopedRecursiveMutex scope(&e->pagesLock);
    FzPageInfo* pageInfo = e->PageInfoByPageNo(pageNo);

    if (change == AnnotationChange::Remove) {
        // Markup and form widgets live in separate vectors.
        int removedPos = VecRemove(pageInfo->annotations, annot);
        if (removedPos < 0) {
            removedPos = VecRemove(pageInfo->widgets, annot);
        }
        ReportIf(removedPos < 0); // must exist in one of the lists
    } else if (change == AnnotationChange::Add) {
        if (annot->type == AnnotationType::Redact) {
            e->createdRedactMark = true;
        }
        int sizeBefore = len(pageInfo->annotations);
        int pos = VecFind(pageInfo->annotations, annot);
        ReportIf(pos >= 0); // shouldn't exist
        VecAppend(pageInfo->annotations, annot);
        int sizeNow = len(pageInfo->annotations);
        ReportIf(sizeBefore != sizeNow - 1);
    } else {
        ReportIf(change != AnnotationChange::Modify);
    }
    {
        auto* ctx = e->Ctx();
        ScopedRecursiveMutex ctxScope(&e->docLock);
        RebuildCommentsFromAnnotations(ctx, pageInfo);
    }
    pageInfo->elementsNeedRebuilding = true;

    // cached display list captured the old annotations; drop it so the next
    // render rebuilds with the new state.
    {
        auto* ctx = e->Ctx();
        ScopedMutex rl(&e->renderLock);
        if (pageInfo->displayList) {
            fz_drop_display_list(ctx, pageInfo->displayList);
            pageInfo->displayList = nullptr;
        }
    }
}

// pdf_bound_annot(), except ink: mupdf pads its /Rect by line width + 6pt, so
// bound the stroke itself. Must be called inside fz_try.
RectF PdfAnnotBounds(fz_context* ctx, pdf_annot* a) {
    fz_rect fallback = pdf_bound_annot(ctx, a);
    if (pdf_annot_type(ctx, a) != PDF_ANNOT_INK) {
        return ToRectF(fallback);
    }
    fz_rect r = fallback;
    bool first = true;
    int nStrokes = pdf_annot_ink_list_count(ctx, a);
    for (int i = 0; i < nStrokes; i++) {
        int nv = pdf_annot_ink_list_stroke_count(ctx, a, i);
        for (int k = 0; k < nv; k++) {
            fz_point p = pdf_annot_ink_list_stroke_vertex(ctx, a, i, k);
            if (first) {
                r = fz_make_rect(p.x, p.y, p.x, p.y);
                first = false;
                continue;
            }
            r = fz_include_point_in_rect(r, p);
        }
    }
    if (first) {
        return ToRectF(fallback);
    }

    // the ink list vertices are already in page space
    return ToRectF(fz_expand_rect(r, pdf_annot_border(ctx, a) / 2));
}

// creates Annotation wrapper around pdf_annot
Annotation* MakeAnnotationWrapper(EngineMupdf* engine, pdf_annot* annot, int pageNo) {
    ReportIf(pageNo < 1);
    ReportIf(!engine->pdfdoc);
    ScopedRecursiveMutex cs(&engine->docLock);

    AnnotationType typ = AnnotationType::Unknown;
    RectF bounds;

    fz_context* ctx = engine->Ctx();
    fz_try(ctx) {
        auto tp = pdf_annot_type(ctx, annot);
        bounds = PdfAnnotBounds(ctx, annot);
        typ = AnnotationTypeFromPdfAnnot(tp);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        // do nothing
    }

    if (typ == AnnotationType::Unknown) {
        // unsupported type or exception in fz_try
        return nullptr;
    }

    Annotation* res = new Annotation();
    res->engine = engine;
    res->pageNo = pageNo;
    res->pdfannot = annot;
    res->bounds = bounds;
    res->type = typ;
    return res;
}

extern "C" fz_buffer* pdfinfo_to_buffer(fz_context* ctx, const char* filename, const char* password);

static void outline_to_buffer_rec(fz_context* ctx, fz_output* out, fz_outline* outline, int level) {
    while (outline) {
        for (int i = 0; i < level; i++) {
            fz_write_byte(ctx, out, '\t');
        }
        fz_write_printf(ctx, out, "%s\t%s\n", outline->title ? outline->title : "", outline->uri ? outline->uri : "");
        if (outline->down) {
            outline_to_buffer_rec(ctx, out, outline->down, level + 1);
        }
        outline = outline->next;
    }
}

TempStr EngineMupdfGetPdfOutline(Str path) {
    fz_context* ctx = fz_new_context(nullptr, nullptr, FZ_STORE_UNLIMITED);
    if (!ctx) {
        return {};
    }
    fz_register_document_handlers(ctx);
    TempStr res;
    fz_document* doc = nullptr;
    fz_outline* outline = nullptr;
    fz_buffer* buf = nullptr;
    fz_output* out = nullptr;
    fz_var(doc);
    fz_var(outline);
    fz_var(buf);
    fz_var(out);
    fz_try(ctx) {
        doc = fz_open_document(ctx, CStrTemp(path));
        outline = fz_load_outline(ctx, doc);
        if (!outline) {
            res = str::DupTemp(StrL("(no outline)"));
        } else {
            buf = fz_new_buffer(ctx, 1024);
            out = fz_new_output_with_buffer(ctx, buf);
            outline_to_buffer_rec(ctx, out, outline, 0);
            fz_close_output(ctx, out);
            unsigned char* data;
            size_t n = fz_buffer_storage(ctx, buf, &data);
            res = str::DupTemp(Str((char*)data, (int)n));
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    fz_drop_output(ctx, out);
    fz_drop_buffer(ctx, buf);
    fz_drop_outline(ctx, outline);
    fz_drop_document(ctx, doc);
    fz_drop_context(ctx);
    return res;
}

// an ebook link as a PDF link: "#note1" becomes "#page=N&view=..." pointing
// at the PDF page it lands on; external links stay. nullptr if unresolvable.
static char* EbookLinkToPdfUri(fz_context* ctx, fz_document* doc, const char* uri) {
    if (!uri) {
        return nullptr;
    }
    if (fz_is_external_link(ctx, uri)) {
        return fz_strdup(ctx, uri);
    }
    fz_link_dest dest = fz_resolve_link_dest(ctx, doc, uri);
    int pageNo = fz_page_number_from_location(ctx, doc, dest.loc);
    if (pageNo < 0) {
        return nullptr;
    }
    dest.loc = fz_make_location(0, pageNo);
    return pdf_new_uri_from_explicit_dest(ctx, dest);
}

// adds links to pdf page pageNo; their rects are already in its coordinates
static void AddEbookLinks(fz_context* ctx, fz_document* doc, pdf_document* pdf, int pageNo, fz_link* links) {
    pdf_page* page = pdf_load_page(ctx, pdf, pageNo);
    for (fz_link* l = links; l; l = l->next) {
        char* uri = nullptr;
        fz_var(uri);
        fz_try(ctx) {
            uri = EbookLinkToPdfUri(ctx, doc, l->uri);
            if (uri) {
                fz_drop_link(ctx, pdf_create_link(ctx, page, l->rect, uri));
            }
        }
        fz_always(ctx) {
            fz_free(ctx, uri);
        }
        fz_catch(ctx) {
            // one broken link shouldn't fail the conversion
            fz_report_error(ctx);
        }
    }
    fz_drop_page(ctx, (fz_page*)page);
}

// copies the ebook's ToC tree as PDF bookmarks, inserting at iter
static void AddEbookOutline(fz_context* ctx, fz_document* doc, fz_outline_iterator* iter, fz_outline* o) {
    for (; o; o = o->next) {
        fz_outline_item item{};
        item.title = o->title;
        item.uri = EbookLinkToPdfUri(ctx, doc, o->uri);
        item.is_open = o->is_open;
        fz_try(ctx) {
            fz_outline_iterator_insert(ctx, iter, &item);
        }
        fz_always(ctx) {
            fz_free(ctx, item.uri);
        }
        fz_catch(ctx) {
            fz_rethrow(ctx);
        }
        if (!o->down) {
            continue;
        }
        // insert leaves iter after the new item: step onto it, then into it
        fz_outline_iterator_prev(ctx, iter);
        fz_outline_iterator_down(ctx, iter);
        AddEbookOutline(ctx, doc, iter, o->down);
        fz_outline_iterator_up(ctx, iter);
        fz_outline_iterator_next(ctx, iter);
    }
}

// lays out an ebook (EPUB, ...) into pages of pageDx x pageDy points with text
// of fontSize points and writes them as a PDF that keeps the text, links and
// ToC (issue #6480). Returns the number of pages, 0 on failure.
int EngineMupdfEbookToPdf(Str srcPath, Str dstPath, float pageDx, float pageDy, float fontSize) {
    fz_context* ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    if (!ctx) {
        return 0;
    }
    fz_register_document_handlers(ctx);
    // same image fix as the viewer (#5805)
    const char* userCss = "img { height: auto !important; max-width: 100% !important; }\n";
    int nPages = 0;
    fz_document* doc = nullptr;
    pdf_document* pdf = nullptr;
    fz_page* page = nullptr;
    fz_device* dev = nullptr;
    pdf_obj* resources = nullptr;
    fz_buffer* contents = nullptr;
    pdf_obj* pageObj = nullptr;
    fz_outline* outline = nullptr;
    fz_outline_iterator* iter = nullptr;
    // per page, in the PDF page's coordinates; added once every page exists,
    // since a link can point at a later page
    Vec<fz_link*> links;
    fz_var(doc);
    fz_var(pdf);
    fz_var(page);
    fz_var(dev);
    fz_var(resources);
    fz_var(contents);
    fz_var(pageObj);
    fz_var(outline);
    fz_var(iter);
    fz_var(nPages);
    fz_try(ctx) {
        doc = fz_open_document(ctx, CStrTemp(srcPath));
        fz_style_document(ctx, doc, 1, userCss);
        fz_layout_document(ctx, doc, pageDx, pageDy, fontSize);
        int count = fz_count_pages(ctx, doc);
        pdf = pdf_create_document(ctx);
        for (int i = 0; i < count; i++) {
            page = fz_load_page(ctx, doc, i);
            fz_rect box = fz_bound_page_box(ctx, page, FZ_CROP_BOX);
            fz_matrix ctm = fz_translate(-box.x0, -box.y0);
            box = fz_transform_rect(box, ctm);
            dev = pdf_page_write(ctx, pdf, box, &resources, &contents);
            fz_run_page(ctx, page, dev, ctm, nullptr);
            fz_close_device(ctx, dev);
            fz_drop_device(ctx, dev);
            dev = nullptr;
            pageObj = pdf_add_page(ctx, pdf, box, 0, resources, contents);
            pdf_insert_page(ctx, pdf, -1, pageObj);
            pdf_drop_obj(ctx, pageObj);
            pageObj = nullptr;
            pdf_drop_obj(ctx, resources);
            resources = nullptr;
            fz_drop_buffer(ctx, contents);
            contents = nullptr;

            fz_link* pageLinks = fz_load_links(ctx, page);
            VecAppend(links, pageLinks);
            for (fz_link* l = pageLinks; l; l = l->next) {
                l->rect = fz_transform_rect(l->rect, ctm);
            }
            fz_drop_page(ctx, page);
            page = nullptr;
        }
        for (int i = 0; i < count; i++) {
            AddEbookLinks(ctx, doc, pdf, i, links[i]);
        }
        outline = fz_load_outline(ctx, doc);
        if (outline) {
            iter = pdf_new_outline_iterator(ctx, pdf);
            AddEbookOutline(ctx, doc, iter, outline);
        }
        pdf_write_options opts{};
        pdf_parse_write_options(ctx, &opts, "compress");
        pdf_save_document(ctx, pdf, CStrTemp(dstPath), &opts);
        nPages = count;
    }
    fz_always(ctx) {
        fz_drop_outline_iterator(ctx, iter);
        fz_drop_outline(ctx, outline);
        for (fz_link* l : links) {
            fz_drop_link(ctx, l);
        }
        fz_drop_device(ctx, dev);
        pdf_drop_obj(ctx, pageObj);
        pdf_drop_obj(ctx, resources);
        fz_drop_buffer(ctx, contents);
        fz_drop_page(ctx, page);
        pdf_drop_document(ctx, pdf);
        fz_drop_document(ctx, doc);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        nPages = 0;
    }
    fz_drop_context(ctx);
    if (nPages == 0) {
        file::Delete(dstPath);
    }
    return nPages;
}

// --- Extract Pages for documents that aren't PDF (#6509) ---

// index in sel of the page a link or bookmark points at, -1 if not extracted
static int ExtractedPageIdx(fz_context* ctx, fz_document* doc, const Vec<Location>& sel, const char* uri) {
    fz_link_dest dest = fz_resolve_link_dest(ctx, doc, uri);
    if (dest.loc.page < 0) {
        return -1;
    }
    Location loc{dest.loc.chapter + 1, dest.loc.page + 1};
    for (int i = 0; i < len(sel); i++) {
        if (sel[i] == loc) {
            return i;
        }
    }
    return -1;
}

// a link's uri in the new PDF: external ones as they are, internal ones only
// when they point at an extracted page
static char* ExtractedLinkUri(fz_context* ctx, fz_document* doc, const Vec<Location>& sel, const char* uri) {
    if (!uri) {
        return nullptr;
    }
    if (fz_is_external_link(ctx, uri)) {
        return fz_strdup(ctx, uri);
    }
    int idx = ExtractedPageIdx(ctx, doc, sel, uri);
    if (idx < 0) {
        return nullptr;
    }
    fz_link_dest dest = fz_resolve_link_dest(ctx, doc, uri);
    dest.loc = fz_make_location(0, idx);
    return pdf_new_uri_from_explicit_dest(ctx, dest);
}

static void AddExtractedLinks(fz_context* ctx, fz_document* doc, pdf_document* pdf, const Vec<Location>& sel,
                              int pageIdx, fz_link* links) {
    pdf_page* page = pdf_load_page(ctx, pdf, pageIdx);
    for (fz_link* l = links; l; l = l->next) {
        char* uri = nullptr;
        fz_var(uri);
        fz_try(ctx) {
            uri = ExtractedLinkUri(ctx, doc, sel, l->uri);
            if (uri) {
                fz_drop_link(ctx, pdf_create_link(ctx, page, l->rect, uri));
            }
        }
        fz_always(ctx) {
            fz_free(ctx, uri);
        }
        fz_catch(ctx) {
            // one broken link shouldn't fail the extraction
            fz_report_error(ctx);
        }
    }
    fz_drop_page(ctx, (fz_page*)page);
}

// the bookmarks that point at extracted pages; one that doesn't is left out
// and its children move up to its place
static void AddExtractedOutline(fz_context* ctx, fz_document* doc, const Vec<Location>& sel, fz_outline_iterator* iter,
                                fz_outline* o) {
    for (; o; o = o->next) {
        char* uri = o->uri ? ExtractedLinkUri(ctx, doc, sel, o->uri) : nullptr;
        if (!uri) {
            AddExtractedOutline(ctx, doc, sel, iter, o->down);
            continue;
        }
        fz_outline_item item{};
        item.title = o->title;
        item.uri = uri;
        item.is_open = o->is_open;
        fz_try(ctx) {
            fz_outline_iterator_insert(ctx, iter, &item);
        }
        fz_always(ctx) {
            fz_free(ctx, uri);
        }
        fz_catch(ctx) {
            fz_rethrow(ctx);
        }
        if (!o->down) {
            continue;
        }
        // insert leaves iter after the new item: step onto it, then into it
        fz_outline_iterator_prev(ctx, iter);
        fz_outline_iterator_down(ctx, iter);
        AddExtractedOutline(ctx, doc, sel, iter, o->down);
        fz_outline_iterator_up(ctx, iter);
        fz_outline_iterator_next(ctx, iter);
    }
}

// Writes the given pages (1-based, as the viewer numbers them) of an open
// document that isn't a PDF -- XPS, EPUB as laid out, FB2, ... -- to a new PDF
// as vector content, keeping text, the links between kept pages and the
// bookmarks to them. A PDF goes through pdfclean instead, which keeps more.
bool EngineMupdfExtractPagesToPdf(EngineBase* engine, const Vec<int>& pages, Str destPath) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e || !e->_doc || e->pdfdoc || len(pages) == 0 || len(destPath) == 0) {
        return false;
    }
    fz_context* ctx = e->Ctx();
    if (!ctx) {
        return false;
    }

    // locations first: loading a page lays out its chapter, which renumbers
    // the pages after it
    Vec<Location> sel;
    for (int pageNo : pages) {
        Location loc = e->LocationFromPageNo(pageNo);
        if (!loc.IsValid()) {
            return false;
        }
        VecAppend(sel, loc);
    }

    // fz_throw longjmps past destructors, so every lock is taken outside fz_try
    pdf_document* pdf = nullptr;
    fz_try(ctx) {
        pdf = pdf_create_document(ctx);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return false;
    }

    // per extracted page, in the new page's coordinates; added once every page
    // exists, since a link can point at a later one
    Vec<fz_link*> links;
    bool ok = true;
    for (Location loc : sel) {
        FzPageInfo* pageInfo = e->GetFzPageInfo(loc, false, nullptr);
        if (!pageInfo) {
            ok = false;
            break;
        }
        // as RenderPage: a restyle drops fz_page under these locks
        ScopedMutex cs(&e->renderLock);
        ScopedRecursiveMutex docScope(&e->docLock);
        fz_page* page = pageInfo->page;
        if (!page) {
            ok = false;
            break;
        }
        pdf_obj* resources = nullptr;
        fz_buffer* contents = nullptr;
        pdf_obj* pageObj = nullptr;
        fz_device* dev = nullptr;
        fz_link* pageLinks = nullptr;
        fz_var(resources);
        fz_var(contents);
        fz_var(pageObj);
        fz_var(dev);
        fz_var(pageLinks);
        fz_try(ctx) {
            fz_rect box = fz_bound_page_box(ctx, page, FZ_CROP_BOX);
            fz_matrix ctm = fz_translate(-box.x0, -box.y0);
            box = fz_transform_rect(box, ctm);
            dev = pdf_page_write(ctx, pdf, box, &resources, &contents);
            fz_run_page(ctx, page, dev, ctm, nullptr);
            fz_close_device(ctx, dev);
            pageObj = pdf_add_page(ctx, pdf, box, 0, resources, contents);
            pdf_insert_page(ctx, pdf, -1, pageObj);
            pageLinks = fz_load_links(ctx, page);
            for (fz_link* l = pageLinks; l; l = l->next) {
                l->rect = fz_transform_rect(l->rect, ctm);
            }
        }
        fz_always(ctx) {
            fz_drop_device(ctx, dev);
            pdf_drop_obj(ctx, pageObj);
            pdf_drop_obj(ctx, resources);
            fz_drop_buffer(ctx, contents);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            ok = false;
        }
        if (!ok) {
            fz_drop_link(ctx, pageLinks);
            break;
        }
        VecAppend(links, pageLinks);
    }

    if (ok) {
        ScopedRecursiveMutex docScope(&e->docLock);
        fz_outline* outline = nullptr;
        fz_outline_iterator* iter = nullptr;
        fz_var(outline);
        fz_var(iter);
        fz_try(ctx) {
            for (int i = 0; i < len(sel); i++) {
                AddExtractedLinks(ctx, e->_doc, pdf, sel, i, links[i]);
            }
            outline = fz_load_outline(ctx, e->_doc);
            if (outline) {
                iter = pdf_new_outline_iterator(ctx, pdf);
                AddExtractedOutline(ctx, e->_doc, sel, iter, outline);
            }
            pdf_write_options opts{};
            pdf_parse_write_options(ctx, &opts, "compress");
            pdf_save_document(ctx, pdf, CStrTemp(destPath), &opts);
        }
        fz_always(ctx) {
            fz_drop_outline_iterator(ctx, iter);
            fz_drop_outline(ctx, outline);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            ok = false;
        }
    }

    for (fz_link* l : links) {
        fz_drop_link(ctx, l);
    }
    pdf_drop_document(ctx, pdf);
    if (!ok) {
        logf("EngineMupdfExtractPagesToPdf: failed for '%s'\n", destPath);
        file::Delete(destPath);
    }
    return ok;
}

TempStr EngineMupdfGetPdfInfo(Str path, Str password) {
    fz_context* ctx = fz_new_context(nullptr, nullptr, FZ_STORE_UNLIMITED);
    if (!ctx) {
        return {};
    }
    fz_register_document_handlers(ctx);
    TempStr res;
    fz_buffer* buf = nullptr;
    fz_var(buf);
    fz_try(ctx) {
        buf = pdfinfo_to_buffer(ctx, CStrTemp(path), CStrTemp(password));
        unsigned char* data;
        size_t n = fz_buffer_storage(ctx, buf, &data);
        res = str::DupTemp(Str((char*)data, (int)n));
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    fz_drop_buffer(ctx, buf);
    fz_drop_context(ctx);
    return res;
}

// The free text being edited in place is left out of rendering, so the page
// shows through the edit box without the annotation's text doubled (#6534).
// nullptr ends that. The caller re-renders the page.
void EngineMupdfSetEditedAnnot(EngineBase* engine, Annotation* annot) {
    EngineMupdf* e = AsEngineMupdf(engine);
    if (!e) {
        return;
    }
    ScopedMutex render(&e->renderLock);
    ScopedRecursiveMutex doc(&e->docLock);
    e->editedAnnot = annot ? annot->pdfannot : nullptr;
}
