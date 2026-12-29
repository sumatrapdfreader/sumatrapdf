/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Ported from the SumatraPDF+ fork by tinypocket
// (github.com/tinypocket/sumatrapdf, branch sumatraplus-ui-updates).

// Editing what is drawn on a PDF page (the page's content stream), the way
// editors like PDF-XChange do: pick a line of text, a picture or a shape, then
// move it, resize it, delete it or change its text.
//
// Finding elements: the content stream is split into operators. A "part" is
// one painted thing: a path (its construction operators plus the paint
// operator), an image or form XObject, an inline image, a shading, or a run of
// text inside BT..ET that starts at a text-positioning operator (Td, TD, Tm,
// T*, ', ") and lasts until the next one. To learn where each part lands on
// the page, a copy of the stream with every part wrapped in a marked-content
// tag (/SumEl<n> BMC .. EMC) is run through MuPDF's interpreter into a device
// that adds up the ink of each tag. Text parts on the same line next to each
// other become one element (a line of text); everything else is one element
// per part.
//
// Editing rewrites the stream, leaving every operator that isn't touched byte
// for byte as it was:
// - moving or resizing a non-text part wraps it in "q <m> cm .. Q" (or, when
//   it already sits alone in such a block, changes that block's matrix);
// - moving a text part sets the text matrix just before it (and puts the
//   original back right after it), so the graphics and text state that later
//   operators depend on is left alone;
// - deleting drops the part's painting operators (for text, only the
//   string-showing ones, so font and state changes stay in effect);
// - changing text drops the old strings and shows the new one at the first
//   string's position, in the same font when that font has every glyph needed,
//   or else in a standard font that looks close.

#include "base/Base.h"
#include "base/Pixmap.h"
#include <mupdf/pdf.h>
#include <mupdf/ucdn.h>
#include "gui/UIModels.h"
#include "Annotation.h"
#include "Settings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineMupdf.h"
#include "PdfContentEdit.h"

struct Part {
    PdfElemKind kind = PdfElemKind::Path;
    int opStart = 0; // ops [opStart, opEnd)
    int opEnd = 0;
    // text: the positioning op the part starts with, -1 when it starts right
    // after BT (then opStart is the op after BT)
    int posOp = -1;
    int firstShowOp = -1;
    fz_matrix ctm = fz_identity; // user space -> page space at the part
    fz_matrix tlmBefore = fz_identity;
    fz_matrix tlmAfter = fz_identity;
    char font[kOpNameLen]{};
    float fontSize = 0; // the Tf size (text space)

    // from running the page
    fz_rect bbox = fz_empty_rect;
    str::Builder* text = nullptr;
    float size = 0; // font size in page units
    u32 color = 0;  // 0x00BBGGRR
    bool hasColor = false;
    bool hasPrevGlyph = false;
    fz_point prevOrigin{};
    fz_point prevDir{};
    float prevAdv = 0;
    int prevUcs = 0;
};

struct PdfPageContent {
    int pageNo = 0;
    Str data; // the page's content as loaded (owned)
    Vec<PdfOp> ops;
    Vec<Part> parts;
    Vec<PdfElem> elems;
    fz_matrix pageCtm = fz_identity;
    fz_rect pageRect = fz_empty_rect;
};

// ----- reading the content stream

PdfOpKind PdfContentOpKind(const char* kw) {
    struct KwKind {
        const char* kw;
        PdfOpKind kind;
    };
    static const KwKind kinds[] = {
        {"q", PdfOpKind::q},          {"Q", PdfOpKind::Q},          {"cm", PdfOpKind::cm},
        {"BT", PdfOpKind::BT},        {"ET", PdfOpKind::ET},        {"Tm", PdfOpKind::Tm},
        {"Td", PdfOpKind::Td},        {"TD", PdfOpKind::TD},        {"T*", PdfOpKind::TStar},
        {"TL", PdfOpKind::TL},        {"Tf", PdfOpKind::Tf},        {"Tj", PdfOpKind::Tj},
        {"TJ", PdfOpKind::TJ},        {"'", PdfOpKind::Quote},      {"\"", PdfOpKind::DQuote},
        {"m", PdfOpKind::PathCons},   {"l", PdfOpKind::PathCons},   {"c", PdfOpKind::PathCons},
        {"v", PdfOpKind::PathCons},   {"y", PdfOpKind::PathCons},   {"h", PdfOpKind::PathCons},
        {"re", PdfOpKind::PathCons},  {"S", PdfOpKind::PathPaint},  {"s", PdfOpKind::PathPaint},
        {"f", PdfOpKind::PathPaint},  {"F", PdfOpKind::PathPaint},  {"f*", PdfOpKind::PathPaint},
        {"B", PdfOpKind::PathPaint},  {"B*", PdfOpKind::PathPaint}, {"b", PdfOpKind::PathPaint},
        {"b*", PdfOpKind::PathPaint}, {"n", PdfOpKind::PathEnd},    {"W", PdfOpKind::Clip},
        {"W*", PdfOpKind::Clip},      {"Do", PdfOpKind::Do},        {"BI", PdfOpKind::BI},
        {"sh", PdfOpKind::sh},
    };
    for (const KwKind& k : kinds) {
        if (strcmp(kw, k.kw) == 0) {
            return k.kind;
        }
    }
    return PdfOpKind::Other;
}

static bool IsPdfWhite(u8 c) {
    return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == 0;
}

static bool IsPdfDelim(u8 c) {
    return IsPdfWhite(c) || c == '/' || c == '[' || c == ']' || c == '<' || c == '>' || c == '(' || c == ')' ||
           c == '{' || c == '}' || c == '%';
}

// the end of an inline image's data: just past "EI" (data starts after "ID")
static int FindInlineImageEnd(const u8* d, int len, int pos) {
    // one whitespace byte separates ID from the data
    if (pos < len && IsPdfWhite(d[pos])) {
        pos++;
    }
    for (int i = pos; i + 1 < len; i++) {
        if (d[i] != 'E' || d[i + 1] != 'I') {
            continue;
        }
        bool before = i == 0 || IsPdfWhite(d[i - 1]);
        bool after = i + 2 >= len || IsPdfDelim(d[i + 2]);
        if (before && after) {
            return i + 2;
        }
    }
    return len;
}

bool PdfContentTokenize(fz_context* ctx, Str data, Vec<PdfOp>& ops) {
    fz_stream* stm = nullptr;
    pdf_lexbuf lb;
    // stack pdf_lexbuf only has PDF_LEXBUF_SMALL bytes; the lexer grows it
    pdf_lexbuf_init(ctx, &lb, PDF_LEXBUF_SMALL);
    bool ok = true;
    float nums[kMaxOpNums];
    int nNums = 0;
    char name[kOpNameLen];
    name[0] = 0;
    fz_var(stm);
    fz_var(ok);
    fz_try(ctx) {
        stm = fz_open_memory(ctx, (const u8*)data.s, (size_t)data.len);
        for (;;) {
            pdf_token tok = pdf_lex(ctx, stm, &lb);
            if (tok == PDF_TOK_EOF) {
                break;
            }
            if (tok == PDF_TOK_ERROR) {
                ok = false;
                break;
            }
            if (tok == PDF_TOK_INT || tok == PDF_TOK_REAL) {
                float v = tok == PDF_TOK_INT ? (float)lb.i : lb.f;
                if (nNums == kMaxOpNums) {
                    memmove(nums, nums + 1, sizeof(float) * (kMaxOpNums - 1));
                    nNums--;
                }
                nums[nNums++] = v;
                continue;
            }
            if (tok == PDF_TOK_NAME) {
                fz_strlcpy(name, lb.scratch, sizeof(name));
                continue;
            }
            if (tok != PDF_TOK_KEYWORD) {
                // strings, arrays, dicts, booleans: operands we don't read
                continue;
            }
            PdfOp op;
            op.kind = PdfContentOpKind(lb.scratch);
            if (op.kind == PdfOpKind::BI) {
                // the image dictionary, then ID, then raw data up to EI
                for (;;) {
                    pdf_token t = pdf_lex(ctx, stm, &lb);
                    if (t == PDF_TOK_EOF || t == PDF_TOK_ERROR) {
                        break;
                    }
                    if (t == PDF_TOK_KEYWORD && strcmp(lb.scratch, "ID") == 0) {
                        int pos = (int)fz_tell(ctx, stm);
                        int end = FindInlineImageEnd((const u8*)data.s, data.len, pos);
                        fz_seek(ctx, stm, end, SEEK_SET);
                        break;
                    }
                }
            }
            op.end = (int)fz_tell(ctx, stm);
            op.nNums = nNums;
            memcpy(op.nums, nums, sizeof(float) * nNums);
            fz_strlcpy(op.name, name, sizeof(op.name));
            VecAppend(ops, op);
            nNums = 0;
            name[0] = 0;
        }
    }
    fz_always(ctx) {
        fz_drop_stream(ctx, stm);
        pdf_lexbuf_fin(ctx, &lb);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        ok = false;
    }
    return ok;
}

static fz_matrix OpMatrix(const PdfOp& op) {
    if (op.nNums < 6) {
        return fz_identity;
    }
    return fz_make_matrix(op.nums[0], op.nums[1], op.nums[2], op.nums[3], op.nums[4], op.nums[5]);
}

static PdfElemKind XObjectKind(fz_context* ctx, pdf_obj* res, const char* name) {
    pdf_obj* xobj = pdf_dict_gets(ctx, pdf_dict_get(ctx, res, PDF_NAME(XObject)), name);
    if (pdf_name_eq(ctx, pdf_dict_get(ctx, xobj, PDF_NAME(Subtype)), PDF_NAME(Image))) {
        return PdfElemKind::Image;
    }
    return PdfElemKind::Form;
}

// Walks the ops, tracking the transformation matrix and the text state, and
// cuts them into parts.
static void FindParts(fz_context* ctx, PdfPageContent* pc, pdf_obj* res) {
    Vec<PdfOp>& ops = pc->ops;
    int n = len(ops);
    // q saves and Q restores all of the graphics state, which the text state
    // (font, size, leading) is part of
    struct GState {
        fz_matrix ctm;
        float leading;
        char font[kOpNameLen];
        float fontSize;
    };
    Vec<GState> stack;
    fz_matrix ctm = fz_identity;
    bool inText = false;
    fz_matrix tlm = fz_identity;
    float leading = 0;
    char font[kOpNameLen]{};
    float fontSize = 0;
    int pathStart = -1;
    bool pathClip = false;

    bool haveText = false;
    Part text;
    bool textHasShow = false;

    auto closeText = [&](int at) {
        if (haveText && textHasShow) {
            text.opEnd = at;
            VecAppend(pc->parts, text);
        }
        haveText = false;
        textHasShow = false;
    };
    auto startText = [&](int opStart, int posOp, fz_matrix before) {
        text = Part();
        text.kind = PdfElemKind::Text;
        text.opStart = opStart;
        text.posOp = posOp;
        text.ctm = fz_concat(ctm, pc->pageCtm);
        text.tlmBefore = before;
        text.tlmAfter = tlm;
        haveText = true;
        textHasShow = false;
    };
    auto noteShow = [&](int i) {
        if (!haveText) {
            return;
        }
        if (!textHasShow) {
            text.firstShowOp = i;
            fz_strlcpy(text.font, font, sizeof(text.font));
            text.fontSize = fontSize;
        }
        textHasShow = true;
    };
    auto addPart = [&](PdfElemKind kind, int start, int end) {
        Part p;
        p.kind = kind;
        p.opStart = start;
        p.opEnd = end;
        p.ctm = fz_concat(ctm, pc->pageCtm);
        VecAppend(pc->parts, p);
    };

    for (int i = 0; i < n; i++) {
        const PdfOp& op = ops[i];
        switch (op.kind) {
            case PdfOpKind::q: {
                GState gs;
                gs.ctm = ctm;
                gs.leading = leading;
                memcpy(gs.font, font, sizeof(gs.font));
                gs.fontSize = fontSize;
                VecAppend(stack, gs);
                break;
            }
            case PdfOpKind::Q:
                if (len(stack) > 0) {
                    GState gs = VecPop(stack);
                    ctm = gs.ctm;
                    leading = gs.leading;
                    memcpy(font, gs.font, sizeof(font));
                    fontSize = gs.fontSize;
                }
                break;
            case PdfOpKind::cm:
                if (op.nNums >= 6) {
                    ctm = fz_concat(OpMatrix(op), ctm);
                }
                break;
            case PdfOpKind::BT:
                closeText(i);
                inText = true;
                tlm = fz_identity;
                startText(i + 1, -1, fz_identity);
                break;
            case PdfOpKind::ET:
                closeText(i);
                inText = false;
                break;
            case PdfOpKind::Tm:
            case PdfOpKind::Td:
            case PdfOpKind::TD:
            case PdfOpKind::TStar:
            case PdfOpKind::Quote:
            case PdfOpKind::DQuote: {
                if (!inText) {
                    break;
                }
                closeText(i);
                fz_matrix before = tlm;
                if (op.kind == PdfOpKind::Tm) {
                    tlm = OpMatrix(op);
                } else if (op.kind == PdfOpKind::Td || op.kind == PdfOpKind::TD) {
                    float tx = op.nNums >= 2 ? op.nums[op.nNums - 2] : 0;
                    float ty = op.nNums >= 2 ? op.nums[op.nNums - 1] : 0;
                    if (op.kind == PdfOpKind::TD) {
                        leading = -ty;
                    }
                    tlm = fz_concat(fz_translate(tx, ty), tlm);
                } else {
                    tlm = fz_concat(fz_translate(0, -leading), tlm);
                }
                startText(i, i, before);
                if (op.kind == PdfOpKind::Quote || op.kind == PdfOpKind::DQuote) {
                    noteShow(i);
                }
                break;
            }
            case PdfOpKind::TL:
                if (op.nNums >= 1) {
                    leading = op.nums[op.nNums - 1];
                }
                break;
            case PdfOpKind::Tf:
                fz_strlcpy(font, op.name, sizeof(font));
                if (op.nNums >= 1) {
                    fontSize = op.nums[op.nNums - 1];
                }
                break;
            case PdfOpKind::Tj:
            case PdfOpKind::TJ:
                if (inText) {
                    noteShow(i);
                }
                break;
            case PdfOpKind::PathCons:
                if (pathStart < 0) {
                    pathStart = i;
                }
                break;
            case PdfOpKind::Clip:
                pathClip = true;
                break;
            case PdfOpKind::PathPaint: {
                int start = pathStart >= 0 ? pathStart : i;
                // a path that also clips stays put: moving it would undo the clip
                if (!pathClip) {
                    addPart(PdfElemKind::Path, start, i + 1);
                }
                pathStart = -1;
                pathClip = false;
                break;
            }
            case PdfOpKind::PathEnd:
                pathStart = -1;
                pathClip = false;
                break;
            case PdfOpKind::Do:
                addPart(XObjectKind(ctx, res, op.name), i, i + 1);
                break;
            case PdfOpKind::BI:
                addPart(PdfElemKind::Image, i, i + 1);
                break;
            case PdfOpKind::sh:
                addPart(PdfElemKind::Shading, i, i + 1);
                break;
            default:
                break;
        }
    }
    closeText(n);
}

// ----- rewriting the content stream

struct Rewrite {
    fz_context* ctx = nullptr;
    int n = 0;
    fz_buffer** pre = nullptr; // inserted before op i (i == n: at the end)
    fz_buffer** rep = nullptr; // replaces op i
};

static void RewriteInit(Rewrite& rw, fz_context* ctx, int nOps) {
    rw.ctx = ctx;
    rw.n = nOps;
    rw.pre = (fz_buffer**)calloc(nOps + 1, sizeof(fz_buffer*));
    rw.rep = (fz_buffer**)calloc(nOps + 1, sizeof(fz_buffer*));
}

static void RewriteFree(Rewrite& rw) {
    for (int i = 0; i <= rw.n; i++) {
        if (rw.pre && rw.pre[i]) {
            fz_drop_buffer(rw.ctx, rw.pre[i]);
        }
        if (rw.rep && rw.rep[i]) {
            fz_drop_buffer(rw.ctx, rw.rep[i]);
        }
    }
    free(rw.pre);
    free(rw.rep);
    rw.pre = nullptr;
    rw.rep = nullptr;
}

static fz_buffer* PreBuf(Rewrite& rw, int i) {
    if (!rw.pre[i]) {
        rw.pre[i] = fz_new_buffer(rw.ctx, 64);
    }
    return rw.pre[i];
}

// replacing op i (an empty replacement deletes it)
static fz_buffer* RepBuf(Rewrite& rw, int i) {
    if (!rw.rep[i]) {
        rw.rep[i] = fz_new_buffer(rw.ctx, 64);
    }
    return rw.rep[i];
}

// numbers as PDF wants them: plain decimals, never exponents
void PdfContentFormatNum(float v, char* s) {
    if (fabsf(v) < 0.00005f) {
        v = 0;
    }
    snprintf(s, 64, "%.4f", v);
    char* end = s + strlen(s);
    if (strchr(s, '.')) {
        while (end > s && end[-1] == '0') {
            *--end = 0;
        }
        if (end > s && end[-1] == '.') {
            *--end = 0;
        }
    }
    if (strcmp(s, "-0") == 0) {
        strcpy(s, "0");
    }
}

static void AppendNum(fz_context* ctx, fz_buffer* buf, float v) {
    char s[64];
    PdfContentFormatNum(v, s);
    fz_append_string(ctx, buf, s);
    fz_append_byte(ctx, buf, ' ');
}

static void AppendMatrixOp(fz_context* ctx, fz_buffer* buf, fz_matrix m, const char* op) {
    AppendNum(ctx, buf, m.a);
    AppendNum(ctx, buf, m.b);
    AppendNum(ctx, buf, m.c);
    AppendNum(ctx, buf, m.d);
    AppendNum(ctx, buf, m.e);
    AppendNum(ctx, buf, m.f);
    fz_append_string(ctx, buf, op);
    fz_append_byte(ctx, buf, '\n');
}

static fz_buffer* BuildRewritten(fz_context* ctx, PdfPageContent* pc, Rewrite& rw) {
    const u8* d = (const u8*)pc->data.s;
    fz_buffer* out = fz_new_buffer(ctx, pc->data.len + 256);
    int prev = 0;
    for (int i = 0; i < rw.n; i++) {
        int end = pc->ops[i].end;
        if (rw.pre[i]) {
            fz_append_byte(ctx, out, '\n');
            fz_append_buffer(ctx, out, rw.pre[i]);
            fz_append_byte(ctx, out, '\n');
        }
        if (rw.rep[i]) {
            fz_append_byte(ctx, out, '\n');
            fz_append_buffer(ctx, out, rw.rep[i]);
            fz_append_byte(ctx, out, '\n');
        } else {
            fz_append_data(ctx, out, d + prev, end - prev);
        }
        prev = end;
    }
    if (rw.pre[rw.n]) {
        fz_append_byte(ctx, out, '\n');
        fz_append_buffer(ctx, out, rw.pre[rw.n]);
        fz_append_byte(ctx, out, '\n');
    }
    if (prev < pc->data.len) {
        fz_append_data(ctx, out, d + prev, pc->data.len - prev);
    }
    return out;
}

// the page's content streams, joined
static fz_buffer* LoadPageContent(fz_context* ctx, pdf_page* page) {
    pdf_obj* contents = pdf_page_contents(ctx, page);
    fz_buffer* buf = fz_new_buffer(ctx, 1024);
    fz_try(ctx) {
        if (pdf_is_array(ctx, contents)) {
            int n = pdf_array_len(ctx, contents);
            for (int i = 0; i < n; i++) {
                fz_buffer* part = pdf_load_stream(ctx, pdf_array_get(ctx, contents, i));
                fz_append_buffer(ctx, buf, part);
                fz_drop_buffer(ctx, part);
                fz_append_byte(ctx, buf, '\n');
            }
        } else if (pdf_is_stream(ctx, contents)) {
            fz_buffer* part = pdf_load_stream(ctx, contents);
            fz_append_buffer(ctx, buf, part);
            fz_drop_buffer(ctx, part);
        }
    }
    fz_catch(ctx) {
        fz_drop_buffer(ctx, buf);
        fz_rethrow(ctx);
    }
    return buf;
}

static Str BufferToStr(fz_context* ctx, fz_buffer* buf) {
    u8* d = nullptr;
    size_t n = fz_buffer_storage(ctx, buf, &d);
    return str::Dup(Str((char*)d, (int)n));
}

// a new content stream for the page; the page's old streams are left in the
// file (unreferenced) and dropped by a full save
static void SetPageContent(fz_context* ctx, pdf_page* page, fz_buffer* buf) {
    pdf_obj* stm = pdf_add_stream(ctx, page->doc, buf, nullptr, 0);
    pdf_dict_put_drop(ctx, page->obj, PDF_NAME(Contents), stm);
}

// ----- finding where each part lands

struct ElemRunState {
    PdfPageContent* pc = nullptr;
    int cur = -1;
    int ignore = 0;
    fz_rect clips[64];
    int nClips = 0;
    int clipOverflow = 0;
    // marked content open: 1 = one of ours, 0 = the document's own
    u8 marks[256];
    int nMarks = 0;
    int markOverflow = 0;
    void (*origBMC)(fz_context*, pdf_processor*, const char*) = nullptr;
    void (*origBDC)(fz_context*, pdf_processor*, const char*, pdf_obj*, pdf_obj*) = nullptr;
    void (*origEMC)(fz_context*, pdf_processor*) = nullptr;
    void (*origET)(fz_context*, pdf_processor*) = nullptr;
};

// only touched on the thread that runs a page for its elements
static thread_local ElemRunState* gElemRun = nullptr;

static constexpr const char* kMarkPrefix = "SumEl";

struct ElemDevice {
    fz_device super;
    ElemRunState* st;
};

static ElemRunState* DevState(fz_device* dev) {
    return ((ElemDevice*)dev)->st;
}

static fz_rect ClipTop(ElemRunState* st) {
    if (st->nClips == 0) {
        return fz_infinite_rect;
    }
    return st->clips[st->nClips - 1];
}

static void PushClip(ElemRunState* st, fz_rect r) {
    if (st->nClips == (int)dimof(st->clips)) {
        st->clipOverflow++;
        return;
    }
    st->clips[st->nClips] = fz_intersect_rect(r, ClipTop(st));
    st->nClips++;
}

static void ElemPopClip(fz_context*, fz_device* dev) {
    ElemRunState* st = DevState(dev);
    if (st->clipOverflow > 0) {
        st->clipOverflow--;
    } else if (st->nClips > 0) {
        st->nClips--;
    }
}

static Part* CurPart(ElemRunState* st) {
    if (st->ignore > 0 || st->cur < 0 || st->cur >= len(st->pc->parts)) {
        return nullptr;
    }
    return &st->pc->parts[st->cur];
}

static void AddInk(ElemRunState* st, fz_rect r) {
    Part* p = CurPart(st);
    if (!p) {
        return;
    }
    r = fz_intersect_rect(r, ClipTop(st));
    if (fz_is_empty_rect(r)) {
        return;
    }
    p->bbox = fz_union_rect(p->bbox, r);
}

static void NoteColor(fz_context* ctx, Part* p, fz_colorspace* cs, const float* color, fz_color_params cp) {
    if (!p || p->hasColor || !cs || !color) {
        return;
    }
    float rgb[3] = {0, 0, 0};
    fz_try(ctx) {
        fz_convert_color(ctx, cs, color, fz_device_rgb(ctx), rgb, nullptr, cp);
    }
    fz_catch(ctx) {
        return;
    }
    auto to8 = [](float v) { return (u8)(fz_clamp(v, 0, 1) * 255 + 0.5f); };
    p->color = (u32)to8(rgb[0]) | ((u32)to8(rgb[1]) << 8) | ((u32)to8(rgb[2]) << 16);
    p->hasColor = true;
}

static void AppendRune(str::Builder* b, int rune) {
    char s[8];
    int n = fz_runetochar(s, rune);
    b->Append(Str(s, n));
}

// the text a fill_text / stroke_text call shows, with spaces where the glyphs
// leave a gap (PDFs often position words instead of showing space characters)
static void CollectText(fz_context* ctx, Part* p, const fz_text* text, fz_matrix ctm) {
    if (!p->text) {
        p->text = new str::Builder();
    }
    for (fz_text_span* span = text->head; span; span = span->next) {
        fz_matrix lin = span->trm;
        lin.e = 0;
        lin.f = 0;
        fz_matrix t = fz_concat(lin, ctm);
        t.e = 0;
        t.f = 0;
        float size = sqrtf(t.c * t.c + t.d * t.d);
        float advScale = sqrtf(t.a * t.a + t.b * t.b);
        fz_point dir = {t.a, t.b};
        if (advScale > 0) {
            dir.x /= advScale;
            dir.y /= advScale;
        } else {
            dir = {1, 0};
        }
        if (size > p->size) {
            p->size = size;
        }
        for (int i = 0; i < span->len; i++) {
            const fz_text_item& it = span->items[i];
            if (it.ucs < 0) {
                continue;
            }
            fz_point org = fz_transform_point(fz_make_point(it.x, it.y), ctm);
            if (p->hasPrevGlyph && it.ucs != ' ' && p->prevUcs != ' ') {
                fz_point expect = {p->prevOrigin.x + p->prevDir.x * p->prevAdv,
                                   p->prevOrigin.y + p->prevDir.y * p->prevAdv};
                float dx = org.x - expect.x;
                float dy = org.y - expect.y;
                float along = dx * dir.x + dy * dir.y;
                float across = fabsf(-dx * dir.y + dy * dir.x);
                if (along > size * 0.22f || along < -size * 0.6f || across > size * 0.5f) {
                    p->text->AppendChar(' ');
                }
            }
            if (it.ucs >= 32) {
                AppendRune(p->text, it.ucs);
            }
            float adv = 0;
            if (it.gid >= 0) {
                adv = fz_advance_glyph(ctx, span->font, it.gid, span->wmode) * advScale;
            }
            p->hasPrevGlyph = true;
            p->prevOrigin = org;
            p->prevDir = dir;
            p->prevAdv = adv;
            p->prevUcs = it.ucs;
        }
    }
}

static void ElemFillPath(fz_context* ctx, fz_device* dev, const fz_path* path, int, fz_matrix ctm, fz_colorspace* cs,
                         const float* color, float, fz_color_params cp) {
    ElemRunState* st = DevState(dev);
    AddInk(st, fz_bound_path(ctx, path, nullptr, ctm));
    NoteColor(ctx, CurPart(st), cs, color, cp);
}

static void ElemStrokePath(fz_context* ctx, fz_device* dev, const fz_path* path, const fz_stroke_state* stroke,
                           fz_matrix ctm, fz_colorspace* cs, const float* color, float, fz_color_params cp) {
    ElemRunState* st = DevState(dev);
    AddInk(st, fz_bound_path(ctx, path, stroke, ctm));
    NoteColor(ctx, CurPart(st), cs, color, cp);
}

static void ElemFillText(fz_context* ctx, fz_device* dev, const fz_text* text, fz_matrix ctm, fz_colorspace* cs,
                         const float* color, float, fz_color_params cp) {
    ElemRunState* st = DevState(dev);
    AddInk(st, fz_bound_text(ctx, text, nullptr, ctm));
    Part* p = CurPart(st);
    if (p) {
        NoteColor(ctx, p, cs, color, cp);
        CollectText(ctx, p, text, ctm);
    }
}

static void ElemStrokeText(fz_context* ctx, fz_device* dev, const fz_text* text, const fz_stroke_state* stroke,
                           fz_matrix ctm, fz_colorspace* cs, const float* color, float, fz_color_params cp) {
    ElemRunState* st = DevState(dev);
    AddInk(st, fz_bound_text(ctx, text, stroke, ctm));
    Part* p = CurPart(st);
    // text that is filled and stroked comes twice; take its characters once
    if (p && (!p->text || p->text->len == 0)) {
        NoteColor(ctx, p, cs, color, cp);
        CollectText(ctx, p, text, ctm);
    }
}

static void ElemFillShade(fz_context* ctx, fz_device* dev, fz_shade* shade, fz_matrix ctm, float, fz_color_params) {
    AddInk(DevState(dev), fz_bound_shade(ctx, shade, ctm));
}

static void ElemFillImage(fz_context*, fz_device* dev, fz_image*, fz_matrix ctm, float, fz_color_params) {
    AddInk(DevState(dev), fz_transform_rect(fz_unit_rect, ctm));
}

static void ElemFillImageMask(fz_context* ctx, fz_device* dev, fz_image*, fz_matrix ctm, fz_colorspace* cs,
                              const float* color, float, fz_color_params cp) {
    ElemRunState* st = DevState(dev);
    AddInk(st, fz_transform_rect(fz_unit_rect, ctm));
    NoteColor(ctx, CurPart(st), cs, color, cp);
}

static void ElemClipPath(fz_context* ctx, fz_device* dev, const fz_path* path, int, fz_matrix ctm, fz_rect) {
    PushClip(DevState(dev), fz_bound_path(ctx, path, nullptr, ctm));
}

static void ElemClipStrokePath(fz_context* ctx, fz_device* dev, const fz_path* path, const fz_stroke_state* stroke,
                               fz_matrix ctm, fz_rect) {
    PushClip(DevState(dev), fz_bound_path(ctx, path, stroke, ctm));
}

static void ElemClipText(fz_context* ctx, fz_device* dev, const fz_text* text, fz_matrix ctm, fz_rect) {
    PushClip(DevState(dev), fz_bound_text(ctx, text, nullptr, ctm));
}

static void ElemClipStrokeText(fz_context* ctx, fz_device* dev, const fz_text* text, const fz_stroke_state* stroke,
                               fz_matrix ctm, fz_rect) {
    PushClip(DevState(dev), fz_bound_text(ctx, text, stroke, ctm));
}

static void ElemClipImageMask(fz_context*, fz_device* dev, fz_image*, fz_matrix ctm, fz_rect) {
    PushClip(DevState(dev), fz_transform_rect(fz_unit_rect, ctm));
}

static void ElemBeginMask(fz_context*, fz_device* dev, fz_rect area, int, fz_colorspace*, const float*,
                          fz_color_params) {
    ElemRunState* st = DevState(dev);
    PushClip(st, area);
    st->ignore++; // what draws the mask isn't ink on the page
}

static void ElemEndMask(fz_context*, fz_device* dev, fz_function*) {
    ElemRunState* st = DevState(dev);
    if (st->ignore > 0) {
        st->ignore--;
    }
}

static int ElemBeginTile(fz_context*, fz_device* dev, fz_rect area, fz_rect, float, float, fz_matrix ctm, int, int) {
    ElemRunState* st = DevState(dev);
    AddInk(st, fz_transform_rect(area, ctm));
    st->ignore++;
    return 0;
}

static void ElemEndTile(fz_context*, fz_device* dev) {
    ElemRunState* st = DevState(dev);
    if (st->ignore > 0) {
        st->ignore--;
    }
}

static fz_device* NewElemDevice(fz_context* ctx, ElemRunState* st) {
    ElemDevice* d = fz_new_derived_device(ctx, ElemDevice);
    d->st = st;
    d->super.fill_path = ElemFillPath;
    d->super.stroke_path = ElemStrokePath;
    d->super.fill_text = ElemFillText;
    d->super.stroke_text = ElemStrokeText;
    d->super.fill_shade = ElemFillShade;
    d->super.fill_image = ElemFillImage;
    d->super.fill_image_mask = ElemFillImageMask;
    d->super.clip_path = ElemClipPath;
    d->super.clip_stroke_path = ElemClipStrokePath;
    d->super.clip_text = ElemClipText;
    d->super.clip_stroke_text = ElemClipStrokeText;
    d->super.clip_image_mask = ElemClipImageMask;
    d->super.pop_clip = ElemPopClip;
    d->super.begin_mask = ElemBeginMask;
    d->super.end_mask = ElemEndMask;
    d->super.begin_tile = ElemBeginTile;
    d->super.end_tile = ElemEndTile;
    return &d->super;
}

static void PushMark(ElemRunState* st, u8 ours) {
    if (st->nMarks == (int)dimof(st->marks)) {
        st->markOverflow++;
        return;
    }
    st->marks[st->nMarks++] = ours;
}

// MuPDF collects the glyphs of a text object and paints them later; draw
// what's collected so it counts toward the part being left
static void FlushText(fz_context* ctx, pdf_processor* proc) {
    if (gElemRun && gElemRun->origET) {
        gElemRun->origET(ctx, proc);
    }
}

static void ElemOpBMC(fz_context* ctx, pdf_processor* proc, const char* tag) {
    ElemRunState* st = gElemRun;
    if (str::StartsWith(Str(tag), Str(kMarkPrefix))) {
        FlushText(ctx, proc);
        st->cur = atoi(tag + strlen(kMarkPrefix));
        PushMark(st, 1);
        return;
    }
    PushMark(st, 0);
    if (st->origBMC) {
        st->origBMC(ctx, proc, tag);
    }
}

static void ElemOpBDC(fz_context* ctx, pdf_processor* proc, const char* tag, pdf_obj* raw, pdf_obj* cooked) {
    ElemRunState* st = gElemRun;
    PushMark(st, 0);
    if (st->origBDC) {
        st->origBDC(ctx, proc, tag, raw, cooked);
    }
}

static void ElemOpEMC(fz_context* ctx, pdf_processor* proc) {
    ElemRunState* st = gElemRun;
    u8 ours = 0;
    if (st->markOverflow > 0) {
        st->markOverflow--;
    } else if (st->nMarks > 0) {
        ours = st->marks[--st->nMarks];
    }
    if (ours) {
        FlushText(ctx, proc);
        st->cur = -1;
        return;
    }
    if (st->origEMC) {
        st->origEMC(ctx, proc);
    }
}

// runs the page's content with every part tagged, filling in part bboxes
static void MeasureParts(fz_context* ctx, pdf_page* page, PdfPageContent* pc, pdf_obj* res) {
    Rewrite rw;
    RewriteInit(rw, ctx, len(pc->ops));
    ElemRunState st;
    st.pc = pc;
    fz_buffer* marked = nullptr;
    fz_device* dev = nullptr;
    pdf_processor* proc = nullptr;
    fz_var(marked);
    fz_var(dev);
    fz_var(proc);
    fz_try(ctx) {
        int nParts = len(pc->parts);
        for (int k = 0; k < nParts; k++) {
            Part& p = pc->parts[k];
            fz_append_printf(ctx, PreBuf(rw, p.opStart), "/%s%d BMC", kMarkPrefix, k);
            fz_append_string(ctx, PreBuf(rw, p.opEnd), " EMC");
        }
        marked = BuildRewritten(ctx, pc, rw);
        dev = NewElemDevice(ctx, &st);
        proc = pdf_new_run_processor(ctx, page->doc, dev, pc->pageCtm, -1, "View", nullptr, nullptr, nullptr, nullptr,
                                     nullptr);
        st.origBMC = proc->op_BMC;
        st.origBDC = proc->op_BDC;
        st.origEMC = proc->op_EMC;
        st.origET = proc->op_ET;
        proc->op_BMC = ElemOpBMC;
        proc->op_BDC = ElemOpBDC;
        proc->op_EMC = ElemOpEMC;
        gElemRun = &st;
        pdf_process_glyph(ctx, proc, page->doc, res, marked);
        pdf_close_processor(ctx, proc);
        fz_close_device(ctx, dev);
    }
    fz_always(ctx) {
        gElemRun = nullptr;
        pdf_drop_processor(ctx, proc);
        fz_drop_device(ctx, dev);
        fz_drop_buffer(ctx, marked);
        RewriteFree(rw);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
}

// ----- elements

static float RectArea(fz_rect r) {
    if (fz_is_empty_rect(r)) {
        return 0;
    }
    return (r.x1 - r.x0) * (r.y1 - r.y0);
}

static RectF ToRect(fz_rect r) {
    return RectF(r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0);
}

// the next text part continues the same line: same baseline and size, and
// it starts where the previous one ended (give or take a word space)
static bool ContinuesLine(const Part& prev, const Part& next) {
    float size = std::max(prev.size, next.size);
    if (size <= 0) {
        return false;
    }
    float ratio = prev.size > 0 && next.size > 0 ? prev.size / next.size : 1;
    if (ratio < 0.7f || ratio > 1.43f) {
        return false;
    }
    float prevMid = (prev.bbox.y0 + prev.bbox.y1) / 2;
    float nextMid = (next.bbox.y0 + next.bbox.y1) / 2;
    if (fabsf(prevMid - nextMid) > size * 0.4f) {
        return false;
    }
    float gap = next.bbox.x0 - prev.bbox.x1;
    return gap > -size * 0.3f && gap < size * 1.5f;
}

static void BuildElements(PdfPageContent* pc) {
    float pageArea = RectArea(pc->pageRect);
    int n = len(pc->parts);
    PdfElem* cur = nullptr;
    str::Builder text;
    auto finishText = [&]() {
        if (cur && cur->kind == PdfElemKind::Text) {
            cur->text = str::Dup(Str(text.els, text.len));
        }
        text.Reset();
    };
    for (int i = 0; i < n; i++) {
        Part& p = pc->parts[i];
        if (fz_is_empty_rect(p.bbox)) {
            continue;
        }
        bool isText = p.kind == PdfElemKind::Text;
        if (isText && cur && cur->kind == PdfElemKind::Text && cur->firstPart + cur->nParts == i &&
            ContinuesLine(pc->parts[i - 1], p)) {
            const Part& prev = pc->parts[i - 1];
            if (p.bbox.x0 - prev.bbox.x1 > std::max(prev.size, p.size) * 0.15f && text.len > 0 &&
                text.LastChar() != ' ') {
                text.AppendChar(' ');
            }
            if (p.text) {
                text.Append(Str(p.text->els, p.text->len));
            }
            cur->nParts++;
            fz_rect u = fz_union_rect(
                fz_rect{cur->bbox.x, cur->bbox.y, cur->bbox.x + cur->bbox.dx, cur->bbox.y + cur->bbox.dy}, p.bbox);
            cur->bbox = ToRect(u);
            cur->fontSize = std::max(cur->fontSize, p.size);
            continue;
        }
        finishText();
        PdfElem el;
        el.kind = p.kind;
        el.bbox = ToRect(p.bbox);
        el.firstPart = i;
        el.nParts = 1;
        el.fontSize = p.size;
        el.color = p.color;
        if (isText && p.text) {
            text.Append(Str(p.text->els, p.text->len));
        }
        if (!isText && pageArea > 0) {
            float covered = RectArea(fz_intersect_rect(p.bbox, pc->pageRect));
            el.background = covered > pageArea * 0.85f;
        }
        VecAppend(pc->elems, el);
        cur = &VecLast(pc->elems);
    }
    finishText();
}

// ----- public API

struct LoadArgs {
    PdfPageContent* pc = nullptr;
};

static bool LoadPage(fz_context* ctx, pdf_page* page, void* arg) {
    PdfPageContent* pc = ((LoadArgs*)arg)->pc;
    bool ok = false;
    fz_buffer* buf = nullptr;
    fz_var(buf);
    fz_var(ok);
    fz_try(ctx) {
        fz_rect mediabox;
        pdf_page_transform(ctx, page, &mediabox, &pc->pageCtm);
        pc->pageRect = fz_bound_page(ctx, (fz_page*)page);
        buf = LoadPageContent(ctx, page);
        pc->data = BufferToStr(ctx, buf);
        pdf_obj* res = pdf_page_resources(ctx, page);
        if (PdfContentTokenize(ctx, pc->data, pc->ops)) {
            FindParts(ctx, pc, res);
            MeasureParts(ctx, page, pc, res);
            ok = true;
        }
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        ok = false;
    }
    return ok;
}

PdfPageContent* PdfContentLoad(EngineBase* engine, int pageNo) {
    auto* pc = new PdfPageContent();
    pc->pageNo = pageNo;
    LoadArgs args;
    args.pc = pc;
    if (!EngineMupdfWithPdfPage(engine, pageNo, nullptr, LoadPage, &args)) {
        PdfContentFree(pc);
        return nullptr;
    }
    BuildElements(pc);
    return pc;
}

void PdfContentFree(PdfPageContent* pc) {
    if (!pc) {
        return;
    }
    for (Part& p : pc->parts) {
        delete p.text;
    }
    for (PdfElem& el : pc->elems) {
        str::Free(el.text);
    }
    str::Free(pc->data);
    delete pc;
}

int PdfContentPageNo(PdfPageContent* pc) {
    return pc ? pc->pageNo : 0;
}

int PdfContentCount(PdfPageContent* pc) {
    return pc ? len(pc->elems) : 0;
}

PdfElem* PdfContentElem(PdfPageContent* pc, int idx) {
    if (!pc || idx < 0 || idx >= len(pc->elems)) {
        return nullptr;
    }
    return &pc->elems[idx];
}

int PdfContentHitTest(PdfPageContent* pc, PointF pt, float slack) {
    if (!pc) {
        return -1;
    }
    int best = -1;
    float bestArea = 0;
    int n = len(pc->elems);
    for (int i = 0; i < n; i++) {
        PdfElem& el = pc->elems[i];
        if (el.background) {
            continue;
        }
        RectF r = el.bbox;
        // thin shapes (rules, underlines) get some room to be hit
        float sx = slack + (r.dx < slack * 2 ? slack : 0);
        float sy = slack + (r.dy < slack * 2 ? slack : 0);
        if (pt.x < r.x - sx || pt.x > r.x + r.dx + sx || pt.y < r.y - sy || pt.y > r.y + r.dy + sy) {
            continue;
        }
        float area = std::max(r.dx, 0.1f) * std::max(r.dy, 0.1f);
        // text wins over a shape behind it (a table cell, a highlight box)
        if (el.kind == PdfElemKind::Text) {
            area *= 0.25f;
        }
        if (best < 0 || area < bestArea) {
            best = i;
            bestArea = area;
        }
    }
    return best;
}

static bool PageStillMatches(fz_context* ctx, pdf_page* page, PdfPageContent* pc) {
    bool same = false;
    fz_buffer* cur = nullptr;
    fz_var(cur);
    fz_var(same);
    fz_try(ctx) {
        cur = LoadPageContent(ctx, page);
        u8* d = nullptr;
        size_t n = fz_buffer_storage(ctx, cur, &d);
        same = (int)n == pc->data.len && memcmp(d, pc->data.s, n) == 0;
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, cur);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        same = false;
    }
    return same;
}

// U = C * T * C^-1: a change T in page space, as a change in the user space
// that C maps onto the page
static fz_matrix UserSpaceChange(fz_matrix C, PdfEditMatrix m) {
    fz_matrix T = fz_make_matrix(m.a, m.b, m.c, m.d, m.e, m.f);
    return fz_concat(fz_concat(C, T), fz_invert_matrix(C));
}

static void TransformTextPart(fz_context* ctx, PdfPageContent* pc, Rewrite& rw, const Part& p, PdfEditMatrix m) {
    fz_matrix U = UserSpaceChange(p.ctm, m);
    int n = len(pc->ops);
    if (p.posOp >= 0 && pc->ops[p.posOp].kind == PdfOpKind::Tm) {
        AppendMatrixOp(ctx, RepBuf(rw, p.posOp), fz_concat(p.tlmAfter, U), "Tm");
    } else {
        int at = p.posOp >= 0 ? p.posOp : p.opStart;
        fz_matrix shifted = fz_concat(p.tlmBefore, U);
        if (p.posOp > 0 && pc->ops[p.posOp - 1].kind == PdfOpKind::Tm) {
            // a Tm right before (left by an earlier move): change it instead
            // of stacking another one
            AppendMatrixOp(ctx, RepBuf(rw, p.posOp - 1), shifted, "Tm");
        } else {
            AppendMatrixOp(ctx, PreBuf(rw, at), shifted, "Tm");
        }
    }
    // put the line matrix back for the text that follows in the same object
    if (p.opEnd < n) {
        PdfOpKind next = pc->ops[p.opEnd].kind;
        if (next != PdfOpKind::ET && next != PdfOpKind::Tm) {
            AppendMatrixOp(ctx, PreBuf(rw, p.opEnd), p.tlmAfter, "Tm");
        }
    }
}

static void TransformOtherPart(fz_context* ctx, PdfPageContent* pc, Rewrite& rw, const Part& p, PdfEditMatrix m) {
    fz_matrix U = UserSpaceChange(p.ctm, m);
    int s = p.opStart;
    int e = p.opEnd;
    int n = len(pc->ops);
    Vec<PdfOp>& ops = pc->ops;
    bool ownBlock = s >= 2 && ops[s - 1].kind == PdfOpKind::cm && ops[s - 1].nNums >= 6 &&
                    ops[s - 2].kind == PdfOpKind::q && e < n && ops[e].kind == PdfOpKind::Q;
    if (ownBlock) {
        // "q E cm <part> Q": p.ctm already includes E
        fz_matrix E = OpMatrix(ops[s - 1]);
        AppendMatrixOp(ctx, RepBuf(rw, s - 1), fz_concat(U, E), "cm");
        return;
    }
    fz_buffer* pre = PreBuf(rw, s);
    fz_append_string(ctx, pre, "q ");
    AppendMatrixOp(ctx, pre, U, "cm");
    fz_append_string(ctx, PreBuf(rw, e), "Q");
}

// drops the string-showing ops of a text part; ' and " also move to the next
// line, which has to stay
static void DeleteTextShows(fz_context* ctx, PdfPageContent* pc, Rewrite& rw, const Part& p) {
    for (int i = p.opStart; i < p.opEnd; i++) {
        const PdfOp& op = pc->ops[i];
        if (op.kind == PdfOpKind::Tj || op.kind == PdfOpKind::TJ) {
            RepBuf(rw, i);
        } else if (op.kind == PdfOpKind::Quote) {
            fz_append_string(ctx, RepBuf(rw, i), "T*");
        } else if (op.kind == PdfOpKind::DQuote) {
            fz_buffer* b = RepBuf(rw, i);
            float aw = op.nNums >= 2 ? op.nums[op.nNums - 2] : 0;
            float ac = op.nNums >= 2 ? op.nums[op.nNums - 1] : 0;
            AppendNum(ctx, b, aw);
            fz_append_string(ctx, b, "Tw ");
            AppendNum(ctx, b, ac);
            fz_append_string(ctx, b, "Tc T*");
        }
    }
}

static void DeleteOtherPart(PdfPageContent*, Rewrite& rw, const Part& p) {
    for (int i = p.opStart; i < p.opEnd; i++) {
        RepBuf(rw, i);
    }
}

typedef void (*BuildEditFn)(fz_context* ctx, pdf_page* page, PdfPageContent* pc, Rewrite& rw, PdfElem* el, void* arg);

struct ApplyArgs {
    PdfPageContent* pc = nullptr;
    PdfElem* el = nullptr;
    BuildEditFn fn = nullptr;
    void* arg = nullptr;
};

// runs under the engine's locks and the page's undo step
static bool ApplyEditOnPage(fz_context* ctx, pdf_page* page, void* argp) {
    auto* a = (ApplyArgs*)argp;
    PdfPageContent* pc = a->pc;
    if (!PageStillMatches(ctx, page, pc)) {
        logf("content edit: page %d changed since its elements were found\n", pc->pageNo);
        return false;
    }
    Rewrite rw;
    RewriteInit(rw, ctx, len(pc->ops));
    fz_buffer* out = nullptr;
    fz_var(out);
    fz_try(ctx) {
        a->fn(ctx, page, pc, rw, a->el, a->arg);
        out = BuildRewritten(ctx, pc, rw);
        SetPageContent(ctx, page, out);
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, out);
        RewriteFree(rw);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
    return true;
}

// builds the edit and puts the result in as the page's content, as one undo
// step named undoName
static bool ApplyEdit(EngineBase* engine, PdfPageContent* pc, int idx, const char* undoName, BuildEditFn fn,
                      void* arg) {
    PdfElem* el = PdfContentElem(pc, idx);
    if (!el) {
        return false;
    }
    ApplyArgs a;
    a.pc = pc;
    a.el = el;
    a.fn = fn;
    a.arg = arg;
    return EngineMupdfWithPdfPage(engine, pc->pageNo, undoName, ApplyEditOnPage, &a);
}

static void BuildTransform(fz_context* ctx, pdf_page*, PdfPageContent* pc, Rewrite& rw, PdfElem* el, void* arg) {
    PdfEditMatrix m = *(PdfEditMatrix*)arg;
    for (int i = el->firstPart; i < el->firstPart + el->nParts; i++) {
        const Part& p = pc->parts[i];
        if (p.kind == PdfElemKind::Text) {
            TransformTextPart(ctx, pc, rw, p, m);
        } else {
            TransformOtherPart(ctx, pc, rw, p, m);
        }
    }
}

static void BuildDelete(fz_context* ctx, pdf_page*, PdfPageContent* pc, Rewrite& rw, PdfElem* el, void*) {
    for (int i = el->firstPart; i < el->firstPart + el->nParts; i++) {
        const Part& p = pc->parts[i];
        if (p.kind == PdfElemKind::Text) {
            DeleteTextShows(ctx, pc, rw, p);
        } else {
            DeleteOtherPart(pc, rw, p);
        }
    }
}

bool PdfContentTransformElem(EngineBase* engine, PdfPageContent* pc, int idx, PdfEditMatrix m) {
    bool ok = ApplyEdit(engine, pc, idx, "Move content", BuildTransform, &m);
    logf("content edit: transform element %d on page %d: %s\n", idx, PdfContentPageNo(pc), Str(ok ? "ok" : "failed"));
    return ok;
}

bool PdfContentDeleteElem(EngineBase* engine, PdfPageContent* pc, int idx) {
    bool ok = ApplyEdit(engine, pc, idx, "Delete content", BuildDelete, nullptr);
    logf("content edit: delete element %d on page %d: %s\n", idx, PdfContentPageNo(pc), Str(ok ? "ok" : "failed"));
    return ok;
}

// ----- new text

// the Unicode character a font shows for a character id, -1 if not known
static int UcsForCid(fz_context* ctx, pdf_font_desc* fd, int cid) {
    if (fd->to_unicode) {
        int ucs = pdf_lookup_cmap(fd->to_unicode, cid);
        if (ucs > 0) {
            return ucs;
        }
    }
    if (fd->cid_to_ucs && cid >= 0 && (size_t)cid < fd->cid_to_ucs_len) {
        int ucs = fd->cid_to_ucs[cid];
        if (ucs > 0 && ucs != FZ_REPLACEMENT_CHARACTER) {
            return ucs;
        }
    }
    (void)ctx;
    return -1;
}

static bool FontHasGlyph(fz_context* ctx, pdf_font_desc* fd, int cid, int rune) {
    int gid = pdf_font_cid_to_gid(ctx, fd, cid);
    if (rune == ' ') {
        return gid >= 0;
    }
    if (gid <= 0) {
        return false;
    }
    fz_rect r = fz_bound_glyph(ctx, fd->font, gid, fz_identity);
    return !fz_is_empty_rect(r);
}

// Encodes runes for the font as hex string data, if the font (often a
// subset) has every glyph.
static bool EncodeForPdfFont(fz_context* ctx, pdf_document* doc, pdf_obj* res, const char* fontName, const int* runes,
                             int nRunes, fz_buffer* hex, Str* baseFontOut) {
    pdf_obj* fontObj = pdf_dict_gets(ctx, pdf_dict_get(ctx, res, PDF_NAME(Font)), fontName);
    if (!fontObj) {
        return false;
    }
    const char* baseFont = pdf_dict_get_name(ctx, fontObj, PDF_NAME(BaseFont));
    *baseFontOut = str::Dup(Str(baseFont ? baseFont : ""));
    pdf_obj* subtype = pdf_dict_get(ctx, fontObj, PDF_NAME(Subtype));
    if (pdf_name_eq(ctx, subtype, PDF_NAME(Type3))) {
        return false;
    }
    bool twoByte = pdf_name_eq(ctx, subtype, PDF_NAME(Type0));
    pdf_resource_stack rstack{nullptr, res};
    pdf_font_desc* fd = pdf_load_font(ctx, doc, &rstack, fontObj);
    bool ok = true;
    int* codeOfUcs = nullptr;
    fz_var(codeOfUcs);
    fz_try(ctx) {
        if (twoByte) {
            const char* cmapName = fd->encoding ? fd->encoding->cmap_name : "";
            if (!str::StartsWith(Str(cmapName), StrL("Identity"))) {
                ok = false;
            }
        }
        int maxCode = twoByte ? 0xffff : 0xff;
        for (int i = 0; ok && i < nRunes; i++) {
            int rune = runes[i];
            int code = -1;
            for (int c = 0; c <= maxCode; c++) {
                if (UcsForCid(ctx, fd, c) == rune && FontHasGlyph(ctx, fd, c, rune)) {
                    code = c;
                    break;
                }
            }
            if (code < 0) {
                ok = false;
                break;
            }
            fz_append_printf(ctx, hex, twoByte ? "%04x" : "%02x", code);
        }
    }
    fz_always(ctx) {
        pdf_drop_font(ctx, fd);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        ok = false;
    }
    return ok;
}

static bool NameHas(Str name, const char* what) {
    return str::ContainsI(name, Str(what));
}

// the standard font that looks most like the original
static const char* Base14Like(Str baseFont) {
    bool bold = NameHas(baseFont, "bold") || NameHas(baseFont, "black") || NameHas(baseFont, "heavy") ||
                NameHas(baseFont, "semibold");
    bool italic = NameHas(baseFont, "italic") || NameHas(baseFont, "oblique");
    bool mono = NameHas(baseFont, "courier") || NameHas(baseFont, "mono") || NameHas(baseFont, "consol");
    bool serif = !NameHas(baseFont, "sans") &&
                 (NameHas(baseFont, "times") || NameHas(baseFont, "serif") || NameHas(baseFont, "roman") ||
                  NameHas(baseFont, "georgia") || NameHas(baseFont, "garamond") || NameHas(baseFont, "cambria") ||
                  NameHas(baseFont, "book") || NameHas(baseFont, "minion") || NameHas(baseFont, "palatino") ||
                  NameHas(baseFont, "cmr") || NameHas(baseFont, "lmroman"));
    if (mono) {
        return bold ? (italic ? "Courier-BoldOblique" : "Courier-Bold") : (italic ? "Courier-Oblique" : "Courier");
    }
    if (serif) {
        return bold ? (italic ? "Times-BoldItalic" : "Times-Bold") : (italic ? "Times-Italic" : "Times-Roman");
    }
    return bold ? (italic ? "Helvetica-BoldOblique" : "Helvetica-Bold") : (italic ? "Helvetica-Oblique" : "Helvetica");
}

// a free /SPF<n> name in the page's font resources, or the one already
// holding a font with this BaseFont (added by an earlier edit)
static void FallbackFontName(fz_context* ctx, pdf_obj* fonts, const char* baseFont, char* nameOut, int nameLen,
                             bool* existsOut) {
    *existsOut = false;
    int n = pdf_dict_len(ctx, fonts);
    for (int i = 0; i < n; i++) {
        const char* key = pdf_to_name(ctx, pdf_dict_get_key(ctx, fonts, i));
        if (!str::StartsWith(Str(key), StrL("SPF"))) {
            continue;
        }
        const char* bf = pdf_dict_get_name(ctx, pdf_dict_get_val(ctx, fonts, i), PDF_NAME(BaseFont));
        if (bf && strcmp(bf, baseFont) == 0) {
            fz_strlcpy(nameOut, key, nameLen);
            *existsOut = true;
            return;
        }
    }
    for (int k = 1;; k++) {
        snprintf(nameOut, nameLen, "SPF%d", k);
        if (!pdf_dict_gets(ctx, fonts, nameOut)) {
            return;
        }
    }
}

// the page's own font resources, made writable (resources may be inherited
// from the page tree or shared)
static pdf_obj* PageFontsForWriting(fz_context* ctx, pdf_page* page) {
    pdf_obj* res = pdf_dict_get(ctx, page->obj, PDF_NAME(Resources));
    if (!res) {
        pdf_obj* inherited = pdf_page_resources(ctx, page);
        res = inherited ? pdf_copy_dict(ctx, inherited) : pdf_new_dict(ctx, page->doc, 4);
        pdf_dict_put_drop(ctx, page->obj, PDF_NAME(Resources), res);
    }
    pdf_obj* fonts = pdf_dict_get(ctx, res, PDF_NAME(Font));
    if (!fonts) {
        fonts = pdf_dict_put_dict(ctx, res, PDF_NAME(Font), 4);
    }
    return fonts;
}

static bool FontShowsAll(fz_context* ctx, fz_font* font, const int* runes, int nRunes) {
    for (int i = 0; i < nRunes; i++) {
        if (runes[i] == ' ') {
            continue;
        }
        if (fz_encode_character(ctx, font, runes[i]) <= 0) {
            return false;
        }
    }
    return true;
}

// A font (not a standard one) that has every rune, or null. First the system's
// Arial / Times New Roman through MuPDF's installed loader (works on Windows
// and, with fontconfig, on Linux), then the fallback font of each script the
// text uses: the system's, else the Noto fonts built into the app. Mixed-script
// text that no single font covers fails.
fz_font* PdfContentLoadFontForRunes(fz_context* ctx, bool serif, const int* runes, int nRunes) {
    const char* names[] = {serif ? "Times New Roman" : "Arial", serif ? "Arial" : "Times New Roman"};
    for (const char* name : names) {
        fz_font* font = nullptr;
        fz_try(ctx) {
            font = fz_load_system_font(ctx, name, 0, 0, 0);
        }
        fz_catch(ctx) {
            font = nullptr;
        }
        if (font) {
            if (FontShowsAll(ctx, font, runes, nRunes)) {
                return font;
            }
            fz_drop_font(ctx, font);
        }
    }
    // the scripts the text uses, in order of first use
    Vec<int> scripts;
    for (int i = 0; i < nRunes; i++) {
        int script = ucdn_get_script((uint32_t)runes[i]);
        if (script == UCDN_SCRIPT_COMMON || script == UCDN_SCRIPT_INHERITED || script == UCDN_SCRIPT_UNKNOWN) {
            continue;
        }
        bool seen = false;
        for (int sc : scripts) {
            seen |= sc == script;
        }
        if (!seen && len(scripts) < 8) {
            VecAppend(scripts, script);
        }
    }
    if (len(scripts) == 0) {
        VecAppend(scripts, (int)UCDN_SCRIPT_LATIN);
    }
    for (int script : scripts) {
        fz_font* font = nullptr;
        fz_try(ctx) {
            // borrowed from the context's cache: keep it, it's dropped like
            // the system fonts above
            font = fz_keep_font(ctx, fz_load_fallback_font(ctx, script, FZ_LANG_UNSET, serif, 0, 0));
        }
        fz_catch(ctx) {
            font = nullptr;
        }
        if (font) {
            if (FontShowsAll(ctx, font, runes, nRunes)) {
                return font;
            }
            fz_drop_font(ctx, font);
        }
    }
    return nullptr;
}

// Adds a font that can show the runes and encodes them for it. Latin text
// gets a standard font; anything else a system font, embedded.
static bool EncodeWithFallbackFont(fz_context* ctx, pdf_page* page, Str origBaseFont, const int* runes, int nRunes,
                                   fz_buffer* hex, char* nameOut, int nameLen) {
    bool winAnsi = true;
    for (int i = 0; i < nRunes; i++) {
        if (fz_windows_1252_from_unicode(runes[i]) < 0) {
            winAnsi = false;
            break;
        }
    }
    pdf_obj* fonts = PageFontsForWriting(ctx, page);
    if (winAnsi) {
        const char* base14 = Base14Like(origBaseFont);
        bool exists = false;
        FallbackFontName(ctx, fonts, base14, nameOut, nameLen, &exists);
        if (!exists) {
            fz_font* font = fz_new_base14_font(ctx, base14);
            pdf_obj* ref = nullptr;
            fz_try(ctx) {
                ref = pdf_add_simple_font(ctx, page->doc, font, PDF_SIMPLE_ENCODING_LATIN);
            }
            fz_always(ctx) {
                fz_drop_font(ctx, font);
            }
            fz_catch(ctx) {
                fz_rethrow(ctx);
            }
            pdf_dict_puts_drop(ctx, fonts, nameOut, ref);
        }
        for (int i = 0; i < nRunes; i++) {
            fz_append_printf(ctx, hex, "%02x", fz_windows_1252_from_unicode(runes[i]));
        }
        return true;
    }

    bool serif = !str::ContainsI(Str(Base14Like(origBaseFont)), StrL("Helvetica")) &&
                 !str::ContainsI(Str(Base14Like(origBaseFont)), StrL("Courier"));
    fz_font* font = PdfContentLoadFontForRunes(ctx, serif, runes, nRunes);
    if (!font) {
        return false;
    }
    bool ok = true;
    fz_try(ctx) {
        for (int i = 0; i < nRunes; i++) {
            int gid = fz_encode_character(ctx, font, runes[i]);
            fz_append_printf(ctx, hex, "%04x", gid > 0 ? gid : 0);
        }
        const char* psName = fz_font_name(ctx, font);
        bool exists = false;
        FallbackFontName(ctx, fonts, psName ? psName : "", nameOut, nameLen, &exists);
        if (!exists) {
            pdf_obj* ref = pdf_add_cid_font(ctx, page->doc, font);
            pdf_dict_puts_drop(ctx, fonts, nameOut, ref);
        }
    }
    fz_always(ctx) {
        fz_drop_font(ctx, font);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
    return ok;
}

// a name operand, with the characters names can't hold as #xx
static void AppendName(fz_context* ctx, fz_buffer* buf, const char* name) {
    fz_append_byte(ctx, buf, '/');
    for (const u8* s = (const u8*)name; *s; s++) {
        u8 c = *s;
        if (c < 0x21 || c > 0x7e || c == '#' || IsPdfDelim(c)) {
            fz_append_printf(ctx, buf, "#%02x", c);
        } else {
            fz_append_byte(ctx, buf, c);
        }
    }
    fz_append_byte(ctx, buf, ' ');
}

struct SetTextArgs {
    const int* runes = nullptr;
    int nRunes = 0;
    Vec<int> lineEnds;
    const char* err = nullptr;
};

// Both encoders use a fixed number of hex digits per rune for the chosen
// font. Encode once so the whole edit uses the same font, including fallback.
static void ShowTextLines(fz_context* ctx, fz_buffer* show, fz_buffer* hex, const Part& first, const SetTextArgs& a) {
    u8* data = nullptr;
    size_t digits = fz_buffer_storage(ctx, hex, &data) / a.nRunes;
    float leading = 1.2f * std::abs(first.fontSize);
    int start = 0;
    for (int i = 0; i < len(a.lineEnds); i++) {
        int end = a.lineEnds[i];
        if (end == start) {
            continue;
        }
        if (i > 0) {
            // Position each new line in text space, including rotated text.
            fz_matrix line = fz_concat(fz_translate(0, -i * leading), first.tlmAfter);
            AppendMatrixOp(ctx, show, line, "Tm");
        }
        fz_append_byte(ctx, show, '<');
        fz_append_data(ctx, show, data + start * digits, (end - start) * digits);
        fz_append_string(ctx, show, "> Tj ");
        start = end;
    }
    // Later Td, T* and quote operators are relative to the original line.
    if (len(a.lineEnds) > 1) {
        AppendMatrixOp(ctx, show, first.tlmAfter, "Tm");
    }
}

static void BuildSetText(fz_context* ctx, pdf_page* page, PdfPageContent* pc, Rewrite& rw, PdfElem* el, void* arg) {
    auto* a = (SetTextArgs*)arg;
    const Part& first = pc->parts[el->firstPart];
    if (first.firstShowOp < 0 || !first.font[0]) {
        a->err = "The font of this text is not known.";
        fz_throw(ctx, FZ_ERROR_ARGUMENT, "text without a font");
    }
    // the old strings go; the new one is shown where the first one was
    BuildDelete(ctx, page, pc, rw, el, nullptr);
    if (a->nRunes == 0) {
        return;
    }
    const PdfOp& showOp = pc->ops[first.firstShowOp];
    // ' and " were turned into a move to the next line: show after that
    bool afterLineMove = showOp.kind == PdfOpKind::Quote || showOp.kind == PdfOpKind::DQuote;
    fz_buffer* show = afterLineMove ? RepBuf(rw, first.firstShowOp) : PreBuf(rw, first.firstShowOp);
    if (afterLineMove) {
        fz_append_byte(ctx, show, ' ');
    }
    pdf_obj* res = pdf_page_resources(ctx, page);
    fz_buffer* hex = fz_new_buffer(ctx, 64);
    Str baseFont;
    fz_var(baseFont);
    fz_try(ctx) {
        bool inOrig = EncodeForPdfFont(ctx, page->doc, res, first.font, a->runes, a->nRunes, hex, &baseFont);
        char fallback[32]{};
        if (!inOrig) {
            fz_clear_buffer(ctx, hex);
            if (!EncodeWithFallbackFont(ctx, page, baseFont, a->runes, a->nRunes, hex, fallback, sizeof(fallback))) {
                a->err = "No available font has all of these characters.";
                fz_throw(ctx, FZ_ERROR_ARGUMENT, "no font for the text");
            }
            AppendName(ctx, show, fallback);
            AppendNum(ctx, show, first.fontSize);
            fz_append_string(ctx, show, "Tf ");
        }
        ShowTextLines(ctx, show, hex, first, *a);
        if (!inOrig) {
            // later text in the same object expects the original font
            AppendName(ctx, show, first.font);
            AppendNum(ctx, show, first.fontSize);
            fz_append_string(ctx, show, "Tf");
            logf("content edit: new text needs font %s instead of %s\n", Str(fallback), Str(first.font));
        }
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, hex);
        str::Free(baseFont);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

bool PdfContentSetText(EngineBase* engine, PdfPageContent* pc, int idx, Str utf8, const char** errOut) {
    PdfElem* el = PdfContentElem(pc, idx);
    if (!el || el->kind != PdfElemKind::Text) {
        if (errOut) {
            *errOut = "This is not text.";
        }
        return false;
    }
    SetTextArgs args;
    Vec<int> runes;
    const char* s = utf8.s;
    const char* end = utf8.s + utf8.len;
    while (s && s < end && *s) {
        int rune = 0;
        s += fz_chartorune(&rune, s);
        if (rune == '\r' || rune == '\n') {
            if (rune == '\r' && s < end && *s == '\n') {
                s++;
            }
            VecAppend(args.lineEnds, len(runes));
            continue;
        }
        if (rune == '\t') {
            rune = ' ';
        }
        if (rune < 32) {
            continue;
        }
        VecAppend(runes, rune);
    }
    VecAppend(args.lineEnds, len(runes));
    args.runes = runes.els;
    args.nRunes = len(runes);
    bool ok = ApplyEdit(engine, pc, idx, "Edit text", BuildSetText, &args);
    if (!ok && errOut) {
        *errOut = args.err ? args.err : "The page could not be changed.";
    }
    logf("content edit: set text of element %d on page %d: %s\n", idx, PdfContentPageNo(pc), Str(ok ? "ok" : "failed"));
    return ok;
}
