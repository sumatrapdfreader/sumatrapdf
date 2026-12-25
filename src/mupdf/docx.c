// DOCX to HTML + CSS that MuPDF's HTML layout supports.
// The input is untrusted: all text is escaped, recursion and every value from
// the file are bounded. All lengths are in points, which is the layout unit.

#include "docx.h"
// the XML tree's insides, to prune it
#include "../../ext/mupdf/source/fitz/xml-imp.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DEPTH 128
#define MAX_STYLES 4096
#define MAX_STYLE_CHAIN 16
#define MAX_NOTES 10000
#define MAX_TEXT_BOXES 64
#define MAX_FONT_NAME 64
#define CSS_LEN 768
#define NUM_LEVELS 9
#define MAX_NUMS 20000
#define MAX_COUNTER 1000000
#define MAX_FIELDS 16
#define MAX_INSTR 2048
#define MAX_URL 2000
#define MAX_PENDING 32
#define MAX_BOOKMARK_LINKS 20000
#define MAX_MEASURE_FONTS 16
// Word's default tab stops
#define TAB_STOP 36
#define MAX_TABLE_DEPTH 6
#define MAX_COLS 64
#define MAX_GRID_CELLS 500000
#define MAX_LAYERS (MAX_STYLE_CHAIN * 8)
// Word's default left and right cell margin
#define CELL_MARGIN 5.4f
// assumed width of the text when the document doesn't say its page size
#define DEFAULT_TEXT_WIDTH 468

// height of a single spaced line, in font sizes
#define SINGLE_LINE 1.2f

// bounds on the parts of the file that are looked up again and again
#define MAX_PROPS 64
#define MAX_PROP_VALUE 2048
// a table style and those it is based on
#define MAX_TABLE_CHAIN 4

// images
#define MAX_MEDIA 4096
#define MAX_PLACEHOLDERS 200
#define MAX_IMAGE_SIZE (64 << 20)
#define MAX_IMAGE_TOTAL (256 << 20)
#define MAX_PIXELS (64 * 1000 * 1000)
#define EMU_PER_PT 12700.0f

// a length the file didn't give
#define NO_VALUE -1e30f

enum {
    UNSET = -1
};
enum {
    COLOR_UNSET = -1,
    COLOR_NONE = -2
};
enum {
    VERT_BASE = 0,
    VERT_SUPER = 1,
    VERT_SUB = 2
};
enum {
    JC_UNSET = -1,
    JC_START,
    JC_CENTER,
    JC_END,
    JC_JUSTIFY,
    JC_LEFT,
    JC_RIGHT
};
enum {
    LINE_UNSET,
    LINE_AUTO,
    LINE_EXACT,
    LINE_AT_LEAST
};
enum {
    SIDE_T,
    SIDE_R,
    SIDE_B,
    SIDE_L
};

typedef struct {
    // UNSET, 0 or 1
    signed char b, i, u, strike, caps, small_caps, vanish, rtl;
    signed char vert;
    char has_position;
    float size;     // points, 0 = unset
    float position; // raise in points
    int color, highlight, shading;
    const char *font, *font_ea, *font_cs;
} run_props;

typedef struct {
    char set;
    const char* css; // border style, NULL = no line
    float width, space;
    int color;
} border;

typedef struct {
    signed char jc, page_break_before, contextual, bidi;
    signed char before_auto, after_auto;
    int outline; // UNSET, else 0..9
    int num_id;  // UNSET, 0 = not numbered
    int ilvl;    // UNSET, else 0..NUM_LEVELS-1
    // points
    float left, right, first_line, before, after;
    float before_lines, after_lines; // lines of the document grid
    // in characters
    float left_chars, right_chars, first_chars;
    int line_rule;
    float line; // multiple of single spacing, or points
    int shading;
    border borders[4];
} para_props;

typedef struct {
    const char* id;
    fz_xml* node;
    int resolved;
    int level; // heading level 1..6, else 0
    run_props r;
    para_props p;
} style;

typedef struct {
    const char* id;
    int number; // the number shown
    int is_endnote;
} note_ref;

typedef struct abstract_num {
    int id;
    fz_xml* node;
    const char *style_link, *num_style_link;
    // where the levels and counters are: itself unless numStyleLink
    struct abstract_num* target;
    fz_xml* levels[NUM_LEVELS];
    int counters[NUM_LEVELS];
    unsigned started; // bit per level
} abstract_num;

typedef struct {
    int id;
    abstract_num* abs;
    fz_xml* levels[NUM_LEVELS]; // lvlOverride
    int start[NUM_LEVELS];      // startOverride, UNSET if none
    unsigned applied;           // bit per level: the override took effect
} num_def;

// a complex field: fldChar begin .. separate .. end
typedef struct {
    char instr[MAX_INSTR];
    int len;
    int separated;
    char href[MAX_URL]; // of a HYPERLINK, "" if none
} field;

typedef struct {
    const char *id, *target;
    int external;
    int media; // index + 1 in docx.media, 0 = not looked at yet
} rel;

typedef struct {
    rel* items;
    int n;
    char dir[1024]; // of the source part, targets are relative to it
} rel_table;

typedef struct {
    char* path;     // in the package
    char src[24];   // in the image archive
    fz_buffer* buf; // if there is no image archive
    int w, h;       // pixels, 0 = can't be shown
} media;

typedef struct {
    char name[MAX_FONT_NAME];
    int bold, italic;
    fz_font* font;
} measure_font;

typedef struct {
    fz_output* out;
    fz_archive* arch;  // the package
    fz_archive* store; // images the layout reads by name, NULL: data: URIs
    media* media;
    int num_media, max_media, num_placeholders;
    size_t image_bytes; // read and written
    float page_height;  // of the text, 0 if not known
    int in_math, math_vert;

    fz_xml *styles_xml, *theme_xml, *footnotes_xml, *endnotes_xml;
    fz_xml *numbering_xml, *settings_xml;
    fz_xml *rels_xml, *footnote_rels_xml, *endnote_rels_xml;
    rel_table doc_rels, footnote_rels, endnote_rels;
    rel_table* rels; // of the part being written

    abstract_num* abstracts;
    int num_abstracts;
    num_def* nums;
    int num_nums;

    field* fields;
    int field_depth, unseparated;
    const char* link;      // href of the enclosing w:hyperlink or fldSimple
    const char* note_link; // href of a note's number
    // bookmarks something links to, sorted
    char** targets;
    int num_targets, max_targets;
    // anchors waiting for the next paragraph
    char pending[MAX_PENDING][16];
    int num_pending;

    measure_font fonts[MAX_MEASURE_FONTS];
    int num_fonts;
    style* styles;
    int num_styles;
    style *def_para, *def_char, *def_table;

    float text_width; // of the body text, 0 if the page size isn't known
    float line_pitch; // of the section being written
    float cell_width; // of the text in the enclosing cell
    int table_depth;
    // what the table style says for the cell being written, weakest first
    fz_xml** layers;
    int num_layers;

    // kept off the stack, which the recursion through the document needs
    fz_pool* pool;
    char *url, *anchor, *href;              // scratch of MAX_URL
    struct paragraph* paras[MAX_DEPTH + 2]; // by text box nesting
    int para_depth;

    const char *major_font[3], *minor_font[3]; // latin, ea, cs

    run_props defaults_r;
    para_props defaults_p;
    // what <body> gets; runs and paragraphs only say how they differ
    run_props body;

    int page_break;   // a page break is waiting for the next paragraph
    int has_content;  // a paragraph was written
    float prev_after; // space after the previous paragraph

    note_ref* notes;
    int num_notes, max_notes;
    int note_number; // while writing a note
    int has_rule;
    int note_index; // which of notes[]
    char note_label[16];
    int num_footnotes, num_endnotes;
    const char* note_fmt[2];
    int note_start[2];
} docx;

typedef struct paragraph {
    docx* d;
    const char* tag;
    style* style;
    para_props p;
    run_props base; // run properties of the paragraph itself
    run_props mark; // of the paragraph mark
    float space_before, space_after;
    int level;
    int opened; // an element was written for this paragraph
    int is_open;
    int broke; // had a page break
    char span[CSS_LEN];
    int in_span;
    int in_link;
    char href[MAX_URL]; // of the open <a>
    // set when the paragraph is numbered
    num_def* num;
    int ilvl;
    fz_xml* boxes[MAX_TEXT_BOXES];
    int num_boxes;
} paragraph;

static void write_blocks(fz_context* ctx, docx* d, fz_xml* node, int depth);
static void write_table(fz_context* ctx, docx* d, fz_xml* tbl, int depth);

static int has_text(fz_xml* node, int depth) {
    fz_xml* child;
    if (depth > MAX_DEPTH) return 1;
    for (child = fz_xml_down(node); child; child = fz_xml_next(child)) {
        if (fz_xml_is_tag(child, "t")) {
            const char* s = fz_xml_text(fz_xml_down(child));
            if (s && s[0]) return 1;
        }
        if (fz_xml_is_tag(child, "sym") || fz_xml_is_tag(child, "tbl") || fz_xml_is_tag(child, "footnoteReference") ||
            fz_xml_is_tag(child, "endnoteReference") || fz_xml_is_tag(child, "blip") ||
            fz_xml_is_tag(child, "imagedata"))
            return 1;
        if (has_text(child, depth + 1)) return 1;
    }
    return 0;
}

// attribute "w:name", or without the prefix
static const char* att(fz_context* ctx, fz_xml* node, const char* name) {
    char prefixed[48];
    if (!node) return NULL;
    fz_snprintf(prefixed, sizeof prefixed, "w:%s", name);
    return fz_xml_att_alt(node, prefixed, name);
}

// a child that a list has many of
static int is_list_item(const char* parent, const char* tag) {
    if (!strcmp(parent, "styles")) return !strcmp(tag, "style");
    if (!strcmp(parent, "numbering")) return !strcmp(tag, "abstractNum") || !strcmp(tag, "num");
    if (!strcmp(parent, "abstractNum")) return !strcmp(tag, "lvl");
    if (!strcmp(parent, "num")) return !strcmp(tag, "lvlOverride");
    return !strcmp(parent, "Relationships") && !strcmp(tag, "Relationship");
}

// the bit of a w:tblStylePr's type, 0 if unknown
static unsigned condition_bit(fz_xml* node) {
    static const char* types[] = {"wholeTable", "firstRow",  "lastRow", "firstCol", "lastCol", "band1Vert", "band2Vert",
                                  "band1Horz",  "band2Horz", "neCell",  "nwCell",   "seCell",  "swCell"};
    const char* v = fz_xml_att_alt(node, "w:type", "type");
    int i;
    for (i = 0; v && i < (int)nelem(types); i++)
        if (!strcmp(v, types[i])) return 1u << i;
    return 0;
}

// Styles, numbering, table properties and relationships are looked up once per
// paragraph, run or cell: a long list of children or a long value would make
// that quadratic. Keeps the first child of each name, and all items of lists.
static void prune(fz_xml* node, int depth) {
    const char* seen[MAX_PROPS];
    const char* parent = fz_xml_tag(node);
    fz_xml *child, *next;
    unsigned conditions = 0;
    int i, n = 0;

    for (child = fz_xml_down(node); child; child = next) {
        const char* tag = fz_xml_tag(child);
        struct attribute* a;
        int drop = 0, atts = 0;

        next = fz_xml_next(child);
        if (!tag || !parent) continue; // text
        if (!strcmp(tag, "tblStylePr")) {
            unsigned bit = condition_bit(child);
            drop = !bit || (conditions & bit);
            conditions |= bit;
        } else if (!is_list_item(parent, tag)) {
            for (i = 0; i < n && strcmp(seen[i], tag); i++) {
            }
            drop = i < n || n == MAX_PROPS;
            if (!drop) seen[n++] = tag;
        }
        for (a = child->u.node.u.d.atts; a && atts <= MAX_PROPS; a = a->next, atts++)
            if (a->value && strnlen(a->value, MAX_PROP_VALUE + 1) > MAX_PROP_VALUE) a->value[MAX_PROP_VALUE] = 0;
        if (drop || atts > MAX_PROPS || depth >= MAX_DEPTH) {
            if (child->u.node.prev)
                child->u.node.prev->u.node.next = next;
            else
                node->down = next;
            if (next) next->u.node.prev = child->u.node.prev;
            continue;
        }
        prune(child, depth + 1);
    }
}

static const char* child_val(fz_context* ctx, fz_xml* node, const char* tag) {
    return att(ctx, fz_xml_find_down(node, tag), "val");
}

// an on/off element: absent = UNSET
static int on_off(fz_context* ctx, fz_xml* parent, const char* tag) {
    fz_xml* node = fz_xml_find_down(parent, tag);
    const char* v;
    if (!node) return UNSET;
    v = att(ctx, node, "val");
    if (v && (!strcmp(v, "0") || !strcmp(v, "false") || !strcmp(v, "off") || !strcmp(v, "none"))) return 0;
    return 1;
}

static float bounded(float v, float lo, float hi) {
    if (!(v >= lo)) return v < lo ? lo : 0;
    return v > hi ? hi : v;
}

static float number(const char* s, float lo, float hi) {
    return s ? bounded(fz_atof(s), lo, hi) : 0;
}

// a length in points. Transitional files use a bare number in the given unit,
// strict ones may name a unit.
static float measure(const char* s, float unit) {
    char* end = NULL;
    float n;
    if (!s) return 0;
    n = fz_strtof(s, &end);
    if (!strcmp(end, "pt"))
        unit = 1;
    else if (!strcmp(end, "in"))
        unit = 72;
    else if (!strcmp(end, "cm"))
        unit = 72 / 2.54f;
    else if (!strcmp(end, "mm"))
        unit = 72 / 25.4f;
    else if (!strcmp(end, "pc") || !strcmp(end, "pi"))
        unit = 12;
    return bounded(n * unit, -3168, 3168);
}

static float twips(const char* s) {
    return measure(s, 1.0f / 20);
}

static float opt_twips(fz_context* ctx, fz_xml* node, const char* name, const char* alt, float old) {
    const char* s = att(ctx, node, name);
    if (!s && alt) s = att(ctx, node, alt);
    return s ? twips(s) : old;
}

static float opt_hundredths(fz_context* ctx, fz_xml* node, const char* name, const char* alt, float old) {
    const char* s = att(ctx, node, name);
    if (!s && alt) s = att(ctx, node, alt);
    return s ? number(s, -10000, 10000) / 100 : old;
}

static int hex_color(const char* s) {
    int i, v = 0;
    if (!s || strlen(s) != 6) return COLOR_UNSET;
    for (i = 0; i < 6; i++) {
        int c = s[i];
        if (c >= '0' && c <= '9')
            c -= '0';
        else if (c >= 'a' && c <= 'f')
            c -= 'a' - 10;
        else if (c >= 'A' && c <= 'F')
            c -= 'A' - 10;
        else
            return COLOR_UNSET;
        v = v * 16 + c;
    }
    return v;
}

static int highlight_color(const char* s) {
    static const struct {
        const char* name;
        int color;
    } colors[] = {
        {"black", 0x000000},    {"blue", 0x0000ff},       {"cyan", 0x00ffff},      {"darkBlue", 0x000080},
        {"darkCyan", 0x008080}, {"darkGray", 0x808080},   {"darkGreen", 0x008000}, {"darkMagenta", 0x800080},
        {"darkRed", 0x800000},  {"darkYellow", 0x808000}, {"green", 0x00ff00},     {"lightGray", 0xc0c0c0},
        {"magenta", 0xff00ff},  {"red", 0xff0000},        {"white", 0xffffff},     {"yellow", 0xffff00},
    };
    int i;
    if (!s) return COLOR_UNSET;
    for (i = 0; i < (int)nelem(colors); i++)
        if (!strcmp(s, colors[i].name)) return colors[i].color;
    return COLOR_NONE;
}

// the background of a w:shd
static int shading_color(fz_context* ctx, fz_xml* shd) {
    const char* val = att(ctx, shd, "val");
    const char* fill;
    int c;
    if (!shd) return COLOR_UNSET;
    if (val && !strcmp(val, "solid"))
        c = hex_color(att(ctx, shd, "color"));
    else {
        fill = att(ctx, shd, "fill");
        c = hex_color(fill);
    }
    return c < 0 ? COLOR_NONE : c;
}

/* properties */

static void init_run_props(run_props* r) {
    memset(r, 0, sizeof *r);
    r->b = r->i = r->u = r->strike = r->caps = r->small_caps = r->vanish = r->rtl = UNSET;
    r->vert = UNSET;
    r->color = r->highlight = r->shading = COLOR_UNSET;
}

static void init_para_props(para_props* p) {
    memset(p, 0, sizeof *p);
    p->jc = JC_UNSET;
    p->page_break_before = p->contextual = p->bidi = UNSET;
    p->before_auto = p->after_auto = UNSET;
    p->outline = UNSET;
    p->num_id = p->ilvl = UNSET;
    p->left = p->right = p->first_line = p->before = p->after = NO_VALUE;
    p->left_chars = p->right_chars = p->first_chars = NO_VALUE;
    p->before_lines = p->after_lines = NO_VALUE;
    p->shading = COLOR_UNSET;
}

static const char* theme_font(docx* d, const char* theme) {
    const char* const* fonts;
    int slot = 0;
    if (!theme) return NULL;
    if (!strncmp(theme, "major", 5))
        fonts = d->major_font;
    else if (!strncmp(theme, "minor", 5))
        fonts = d->minor_font;
    else
        return NULL;
    if (strstr(theme, "EastAsia"))
        slot = 1;
    else if (strstr(theme, "Bidi"))
        slot = 2;
    return fonts[slot];
}

// a theme reference wins over a name in the same element
static const char* run_font(fz_context* ctx, docx* d, fz_xml* fonts, const char* name, const char* theme_att,
                            const char* old) {
    const char* v = theme_font(d, att(ctx, fonts, theme_att));
    if (!v) v = att(ctx, fonts, name);
    return v && v[0] && strnlen(v, 256) < 256 ? v : old;
}

static void apply_run_props(fz_context* ctx, docx* d, run_props* r, fz_xml* rpr) {
    fz_xml* node;
    const char* v;
    int t;

    if (!rpr) return;

#define TOGGLE(field, tag)     \
    t = on_off(ctx, rpr, tag); \
    if (t != UNSET) r->field = t;

    // complex script runs have their own bold, italic and size
    t = on_off(ctx, rpr, "rtl");
    if (t == UNSET) t = on_off(ctx, rpr, "cs");
    if (t != UNSET) r->rtl = t;
    TOGGLE(b, r->rtl == 1 ? "bCs" : "b");
    TOGGLE(i, r->rtl == 1 ? "iCs" : "i");
    TOGGLE(strike, "strike");
    TOGGLE(strike, "dstrike");
    TOGGLE(caps, "caps");
    TOGGLE(small_caps, "smallCaps");
    TOGGLE(vanish, "vanish");
#undef TOGGLE

    node = fz_xml_find_down(rpr, "u");
    if (node) {
        v = att(ctx, node, "val");
        r->u = v && strcmp(v, "none");
    }

    v = child_val(ctx, rpr, r->rtl == 1 ? "szCs" : "sz");
    if (!v && r->rtl == 1) v = child_val(ctx, rpr, "sz");
    if (v) {
        float size = measure(v, 0.5f);
        if (size >= 1) r->size = fz_min(size, 1638);
    }

    v = child_val(ctx, rpr, "color");
    if (v) r->color = hex_color(v) >= 0 ? hex_color(v) : COLOR_NONE;

    v = child_val(ctx, rpr, "highlight");
    if (v) r->highlight = highlight_color(v);
    t = shading_color(ctx, fz_xml_find_down(rpr, "shd"));
    if (t != COLOR_UNSET) r->shading = t;

    v = child_val(ctx, rpr, "vertAlign");
    if (v) r->vert = !strcmp(v, "superscript") ? VERT_SUPER : !strcmp(v, "subscript") ? VERT_SUB : VERT_BASE;

    v = child_val(ctx, rpr, "position");
    if (v) {
        r->position = measure(v, 0.5f);
        r->has_position = 1;
    }

    node = fz_xml_find_down(rpr, "rFonts");
    if (node) {
        r->font = run_font(ctx, d, node, "hAnsi", "hAnsiTheme", r->font);
        r->font = run_font(ctx, d, node, "ascii", "asciiTheme", r->font);
        r->font_ea = run_font(ctx, d, node, "eastAsia", "eastAsiaTheme", r->font_ea);
        r->font_cs = run_font(ctx, d, node, "cs", "cstheme", r->font_cs);
    }
}

// Lay the resolved properties of a style over dst. Between a paragraph and a
// character style, the toggle properties cancel out.
static void overlay_run_props(run_props* dst, const run_props* src, int toggle) {
#define TOGGLE(field) \
    if (src->field != UNSET) dst->field = (toggle && dst->field == 1) ? !src->field : src->field;
    TOGGLE(b);
    TOGGLE(i);
    TOGGLE(strike);
    TOGGLE(caps);
    TOGGLE(small_caps);
    TOGGLE(vanish);
#undef TOGGLE
#define COPY(field, unset) \
    if (src->field != unset) dst->field = src->field;
    COPY(u, UNSET);
    COPY(rtl, UNSET);
    COPY(vert, UNSET);
    COPY(size, 0);
    COPY(color, COLOR_UNSET);
    COPY(highlight, COLOR_UNSET);
    COPY(shading, COLOR_UNSET);
    COPY(font, NULL);
    COPY(font_ea, NULL);
    COPY(font_cs, NULL);
#undef COPY
    if (src->has_position) {
        dst->position = src->position;
        dst->has_position = 1;
    }
}

static void apply_border(fz_context* ctx, border* b, fz_xml* node) {
    const char* val;
    if (!node) return;
    val = att(ctx, node, "val");
    b->set = 1;
    if (!val || !strcmp(val, "nil") || !strcmp(val, "none")) {
        b->css = NULL;
        return;
    }
    if (!strcmp(val, "double"))
        b->css = "double";
    else if (!strcmp(val, "dotted"))
        b->css = "dotted";
    else if (!strncmp(val, "dash", 4) || !strncmp(val, "dot", 3))
        b->css = "dashed";
    else
        b->css = "solid";
    b->width = number(att(ctx, node, "sz"), 2, 96) / 8;
    if (b->width == 0) b->width = 0.5f;
    if (!strcmp(val, "double")) b->width *= 3;
    b->space = number(att(ctx, node, "space"), 0, 31);
    b->color = hex_color(att(ctx, node, "color"));
}

// w:firstLine or w:hanging with its ...Chars form, which wins unless it is 0
static void apply_first_line(fz_context* ctx, para_props* p, fz_xml* ind, const char* name, const char* chars_name,
                             float sign) {
    const char* v = att(ctx, ind, name);
    const char* c = att(ctx, ind, chars_name);
    float chars;
    if (!v && !c) return;
    chars = opt_hundredths(ctx, ind, chars_name, NULL, 0);
    p->first_chars = chars && chars != NO_VALUE ? sign * chars : NO_VALUE;
    if (v) p->first_line = sign * twips(v);
}

static void apply_chars(fz_context* ctx, float* dst, fz_xml* ind, const char* name, const char* alt) {
    float chars = opt_hundredths(ctx, ind, name, alt, *dst);
    *dst = chars ? chars : NO_VALUE;
}

// space before or after: a length, else lines of the document grid
static void apply_space(fz_context* ctx, float* points, float* lines, fz_xml* spacing, const char* name,
                        const char* lines_name) {
    if (att(ctx, spacing, name)) {
        *points = opt_twips(ctx, spacing, name, NULL, *points);
        *lines = NO_VALUE;
    } else {
        float n = opt_hundredths(ctx, spacing, lines_name, NULL, 0);
        if (n && n != NO_VALUE) {
            *lines = n;
            *points = NO_VALUE;
        }
    }
}

static void apply_para_props(fz_context* ctx, para_props* p, fz_xml* ppr) {
    fz_xml* node;
    const char* v;
    int t;

    if (!ppr) return;

    v = child_val(ctx, ppr, "jc");
    if (v) {
        if (!strcmp(v, "center"))
            p->jc = JC_CENTER;
        else if (!strcmp(v, "start"))
            p->jc = JC_START;
        else if (!strcmp(v, "end"))
            p->jc = JC_END;
        else if (!strcmp(v, "left"))
            p->jc = JC_LEFT;
        else if (!strcmp(v, "right"))
            p->jc = JC_RIGHT;
        else
            p->jc = JC_JUSTIFY;
    }

    t = on_off(ctx, ppr, "pageBreakBefore");
    if (t != UNSET) p->page_break_before = t;
    t = on_off(ctx, ppr, "contextualSpacing");
    if (t != UNSET) p->contextual = t;
    t = on_off(ctx, ppr, "bidi");
    if (t != UNSET) p->bidi = t;

    v = child_val(ctx, ppr, "outlineLvl");
    if (v) p->outline = (int)number(v, 0, 9);

    node = fz_xml_find_down(ppr, "numPr");
    v = child_val(ctx, node, "numId");
    if (v) p->num_id = fz_maxi(fz_atoi(v), 0);
    v = child_val(ctx, node, "ilvl");
    if (v) p->ilvl = (int)number(v, 0, NUM_LEVELS - 1);

    node = fz_xml_find_down(ppr, "ind");
    if (node) {
        p->left = opt_twips(ctx, node, "left", "start", p->left);
        p->right = opt_twips(ctx, node, "right", "end", p->right);
        apply_first_line(ctx, p, node, "firstLine", "firstLineChars", 1);
        apply_first_line(ctx, p, node, "hanging", "hangingChars", -1);
        apply_chars(ctx, &p->left_chars, node, "leftChars", "startChars");
        apply_chars(ctx, &p->right_chars, node, "rightChars", "endChars");
    }

    node = fz_xml_find_down(ppr, "spacing");
    if (node) {
        apply_space(ctx, &p->before, &p->before_lines, node, "before", "beforeLines");
        apply_space(ctx, &p->after, &p->after_lines, node, "after", "afterLines");
        v = att(ctx, node, "beforeAutospacing");
        if (v) p->before_auto = !strcmp(v, "1") || !strcmp(v, "true") || !strcmp(v, "on");
        v = att(ctx, node, "afterAutospacing");
        if (v) p->after_auto = !strcmp(v, "1") || !strcmp(v, "true") || !strcmp(v, "on");
        v = att(ctx, node, "line");
        if (v) {
            const char* rule = att(ctx, node, "lineRule");
            if (rule && !strcmp(rule, "exact"))
                p->line_rule = LINE_EXACT;
            else if (rule && !strcmp(rule, "atLeast"))
                p->line_rule = LINE_AT_LEAST;
            else
                p->line_rule = LINE_AUTO;
            if (p->line_rule == LINE_AUTO)
                p->line = number(v, 0, 31680) / 240;
            else
                p->line = fz_abs(twips(v));
        }
    }

    t = shading_color(ctx, fz_xml_find_down(ppr, "shd"));
    if (t != COLOR_UNSET) p->shading = t;

    node = fz_xml_find_down(ppr, "pBdr");
    if (node) {
        fz_xml* left = fz_xml_find_down(node, "left");
        fz_xml* right = fz_xml_find_down(node, "right");
        apply_border(ctx, &p->borders[SIDE_T], fz_xml_find_down(node, "top"));
        apply_border(ctx, &p->borders[SIDE_B], fz_xml_find_down(node, "bottom"));
        apply_border(ctx, &p->borders[SIDE_L], left ? left : fz_xml_find_down(node, "start"));
        apply_border(ctx, &p->borders[SIDE_R], right ? right : fz_xml_find_down(node, "end"));
    }
}

/* styles */

static int cmp_style(const void* a, const void* b) {
    return strcmp(((const style*)a)->id, ((const style*)b)->id);
}

static style* find_style(docx* d, const char* id) {
    style key;
    if (!id || !d->num_styles) return NULL;
    key.id = id;
    return bsearch(&key, d->styles, d->num_styles, sizeof(style), cmp_style);
}

// prefix is lower case ASCII; fz_strncasecmp asserts on other first characters
static int has_prefix(const char* s, const char* prefix) {
    for (; *prefix; s++, prefix++)
        if (fz_tolower((unsigned char)*s) != *prefix) return 0;
    return 1;
}

// "heading 1" .. "heading 9", the name Word uses in every language
static int heading_name_level(const char* name) {
    if (!name || !has_prefix(name, "heading ")) return 0;
    if (name[8] < '1' || name[8] > '9' || name[9]) return 0;
    return name[8] - '0';
}

// the style and those it is based on, nearest first
static int style_chain(fz_context* ctx, docx* d, style* s, style** chain) {
    style* cur = s;
    int i, n = 0;

    while (cur && n < MAX_STYLE_CHAIN) {
        for (i = 0; i < n; i++)
            if (chain[i] == cur) break;
        if (i < n) break; // basedOn cycle
        chain[n++] = cur;
        cur = find_style(d, child_val(ctx, cur->node, "basedOn"));
    }
    return n;
}

static void resolve_style(fz_context* ctx, docx* d, style* s) {
    style* chain[MAX_STYLE_CHAIN];
    int i, n, level = 0;

    if (s->resolved) return;
    n = style_chain(ctx, d, s, chain);
    init_run_props(&s->r);
    s->p = d->defaults_p;
    for (i = n - 1; i >= 0; i--) {
        fz_xml* ppr = fz_xml_find_down(chain[i]->node, "pPr");
        int name_level = heading_name_level(child_val(ctx, chain[i]->node, "name"));
        const char* outline = child_val(ctx, ppr, "outlineLvl");
        apply_para_props(ctx, &s->p, ppr);
        apply_run_props(ctx, d, &s->r, fz_xml_find_down(chain[i]->node, "rPr"));
        if (name_level)
            level = name_level;
        else if (outline)
            level = (int)number(outline, 0, 9) + 1;
    }
    // outline level 9 is body text
    s->level = level > 9 ? 0 : fz_mini(level, 6);
    s->resolved = 1;
}

static void load_styles(fz_context* ctx, docx* d) {
    fz_xml* root = fz_xml_root(d->styles_xml);
    fz_xml *node, *defaults;
    int n = 0;

    defaults = fz_xml_find_down(root, "docDefaults");
    apply_run_props(ctx, d, &d->defaults_r, fz_xml_find_down(fz_xml_find_down(defaults, "rPrDefault"), "rPr"));
    apply_para_props(ctx, &d->defaults_p, fz_xml_find_down(fz_xml_find_down(defaults, "pPrDefault"), "pPr"));

    for (node = fz_xml_find_down(root, "style"); node && n < MAX_STYLES; node = fz_xml_find_next(node, "style")) n++;
    if (!n) return;
    d->styles = fz_malloc_array(ctx, n, style);
    memset(d->styles, 0, n * sizeof(style));
    for (node = fz_xml_find_down(root, "style"); node && d->num_styles < n; node = fz_xml_find_next(node, "style")) {
        const char* id = att(ctx, node, "styleId");
        if (!id) continue;
        d->styles[d->num_styles].id = id;
        d->styles[d->num_styles].node = node;
        d->num_styles++;
    }
    qsort(d->styles, d->num_styles, sizeof(style), cmp_style);

    for (n = 0; n < d->num_styles; n++) {
        const char* def = att(ctx, d->styles[n].node, "default");
        const char* type = att(ctx, d->styles[n].node, "type");
        if (!def || !type || (strcmp(def, "1") && strcmp(def, "true") && strcmp(def, "on"))) continue;
        if (!strcmp(type, "paragraph"))
            d->def_para = &d->styles[n];
        else if (!strcmp(type, "character"))
            d->def_char = &d->styles[n];
        else if (!strcmp(type, "table"))
            d->def_table = &d->styles[n];
    }
}

static void load_theme(fz_context* ctx, docx* d) {
    static const char* tags[3] = {"latin", "ea", "cs"};
    fz_xml* scheme = fz_xml_find_dfs(fz_xml_root(d->theme_xml), "fontScheme", NULL, NULL);
    int i, major;

    for (major = 0; major < 2; major++) {
        fz_xml* font = fz_xml_find_down(scheme, major ? "majorFont" : "minorFont");
        const char** dst = major ? d->major_font : d->minor_font;
        for (i = 0; i < 3; i++) {
            const char* face = fz_xml_att(fz_xml_find_down(font, tags[i]), "typeface");
            if (face && face[0] && strnlen(face, 256) < 256) dst[i] = face;
        }
    }
}

/* output */

static void write_rune(fz_context* ctx, fz_output* out, int c) {
    if (c == '&')
        fz_write_string(ctx, out, "&amp;");
    else if (c == '<')
        fz_write_string(ctx, out, "&lt;");
    else if (c == '>')
        fz_write_string(ctx, out, "&gt;");
    else if (c == '"')
        fz_write_string(ctx, out, "&quot;");
    else if (c == '\t')
        fz_write_byte(ctx, out, c);
    else if (c == '\n' || c == '\r')
        fz_write_byte(ctx, out, ' ');
    else if (c >= 32 && !(c >= 0xd800 && c <= 0xdfff) && c != 0xfffe && c != 0xffff && c <= 0x10ffff)
        fz_write_rune(ctx, out, c);
}

static void write_escaped(fz_context* ctx, fz_output* out, const char* s) {
    int c;
    while (s && *s) {
        s += fz_chartorune(&c, s);
        write_rune(ctx, out, c);
    }
}

static void css_add(char* css, const char* fmt, ...) {
    size_t n = strlen(css);
    va_list ap;
    if (n + 1 >= CSS_LEN) return;
    va_start(ap, fmt);
    fz_vsnprintf(css + n, CSS_LEN - n, fmt, ap);
    va_end(ap);
}

// a font name from the file, safe inside a quoted CSS string in an attribute
static void css_add_font(char* css, const char* name) {
    char clean[MAX_FONT_NAME];
    int n = 0, c;
    while (*name) {
        int len = fz_chartorune(&c, name);
        if (c >= 32 && !strchr("'\"\\<>&;{}", c < 128 ? c : 'a') && n + len < MAX_FONT_NAME) {
            memcpy(clean + n, name, len);
            n += len;
        }
        name += len;
    }
    clean[n] = 0;
    css_add(css, "font-family:'%s',serif;", clean);
}

static int same_string(const char* a, const char* b) {
    return a == b || (a && b && !strcmp(a, b));
}

static int text_color(const run_props* r) {
    return r->color < 0 ? 0 : r->color;
}

static int background(const run_props* r) {
    return r->highlight >= 0 ? r->highlight : r->shading;
}

static float font_size(const run_props* r) {
    return r->vert == VERT_SUPER || r->vert == VERT_SUB ? r->size * 0.65f : r->size;
}

// CSS for what differs between r and what is inherited from "up"
static void run_css(char* css, const run_props* r, const char* font, const run_props* up, const char* up_font) {
    int bg = background(r);
    if (font_size(r) != font_size(up)) css_add(css, "font-size:%gpt;", font_size(r));
    if (font && !same_string(font, up_font)) css_add_font(css, font);
    if ((r->b == 1) != (up->b == 1)) css_add(css, "font-weight:%s;", r->b == 1 ? "bold" : "normal");
    if ((r->i == 1) != (up->i == 1)) css_add(css, "font-style:%s;", r->i == 1 ? "italic" : "normal");
    if ((r->small_caps == 1) != (up->small_caps == 1))
        css_add(css, "font-variant:%s;", r->small_caps == 1 ? "small-caps" : "normal");
    if (text_color(r) != text_color(up)) css_add(css, "color:#%06x;", text_color(r));
    if (bg >= 0 && bg != background(up)) css_add(css, "background-color:#%06x;", bg);
    if ((r->u == 1) != (up->u == 1) || (r->strike == 1) != (up->strike == 1)) {
        // the layout draws one decoration per box
        css_add(css, "text-decoration:%s;", r->u == 1 ? "underline" : r->strike == 1 ? "line-through" : "none");
    }
}

/* symbol fonts */

typedef struct {
    unsigned char code;
    unsigned short rune;
} symbol;

static const symbol symbol_font[] = {
    {0x22, 0x2200}, {0x24, 0x2203}, {0x27, 0x220b}, {0x2a, 0x2217}, {0x2d, 0x2212}, {0x40, 0x2245}, {0x41, 0x391},
    {0x42, 0x392},  {0x43, 0x3a7},  {0x44, 0x394},  {0x45, 0x395},  {0x46, 0x3a6},  {0x47, 0x393},  {0x48, 0x397},
    {0x49, 0x399},  {0x4a, 0x3d1},  {0x4b, 0x39a},  {0x4c, 0x39b},  {0x4d, 0x39c},  {0x4e, 0x39d},  {0x4f, 0x39f},
    {0x50, 0x3a0},  {0x51, 0x398},  {0x52, 0x3a1},  {0x53, 0x3a3},  {0x54, 0x3a4},  {0x55, 0x3a5},  {0x56, 0x3c2},
    {0x57, 0x3a9},  {0x58, 0x39e},  {0x59, 0x3a8},  {0x5a, 0x396},  {0x5c, 0x2234}, {0x5e, 0x22a5}, {0x61, 0x3b1},
    {0x62, 0x3b2},  {0x63, 0x3c7},  {0x64, 0x3b4},  {0x65, 0x3b5},  {0x66, 0x3c6},  {0x67, 0x3b3},  {0x68, 0x3b7},
    {0x69, 0x3b9},  {0x6a, 0x3d5},  {0x6b, 0x3ba},  {0x6c, 0x3bb},  {0x6d, 0x3bc},  {0x6e, 0x3bd},  {0x6f, 0x3bf},
    {0x70, 0x3c0},  {0x71, 0x3b8},  {0x72, 0x3c1},  {0x73, 0x3c3},  {0x74, 0x3c4},  {0x75, 0x3c5},  {0x76, 0x3d6},
    {0x77, 0x3c9},  {0x78, 0x3be},  {0x79, 0x3c8},  {0x7a, 0x3b6},  {0xa3, 0x2264}, {0xa5, 0x221e}, {0xa7, 0x2663},
    {0xa8, 0x2666}, {0xa9, 0x2665}, {0xaa, 0x2660}, {0xab, 0x2194}, {0xac, 0x2190}, {0xad, 0x2191}, {0xae, 0x2192},
    {0xaf, 0x2193}, {0xb0, 0xb0},   {0xb1, 0xb1},   {0xb3, 0x2265}, {0xb4, 0xd7},   {0xb6, 0x2202}, {0xb7, 0x2022},
    {0xb8, 0xf7},   {0xb9, 0x2260}, {0xbb, 0x2248}, {0xbe, 0x2014}, {0xc7, 0x2229}, {0xc8, 0x222a}, {0xce, 0x2208},
    {0xd1, 0x2207}, {0xd2, 0xae},   {0xd3, 0xa9},   {0xd5, 0x220f}, {0xd6, 0x221a}, {0xd7, 0x22c5}, {0xdb, 0x21d4},
    {0xdc, 0x21d0}, {0xde, 0x21d2}, {0xe5, 0x2211}, {0xf2, 0x222b},
};

static const symbol wingdings[] = {
    {0x22, 0x2702}, {0x46, 0x261e}, {0x4a, 0x263a}, {0x6c, 0x25cf}, {0x6d, 0x274d}, {0x6e, 0x25a0}, {0x6f, 0x25a1},
    {0x71, 0x2751}, {0x72, 0x2752}, {0x75, 0x25c6}, {0x76, 0x2756}, {0x9e, 0xb7},   {0x9f, 0x2022}, {0xa1, 0x25cb},
    {0xa7, 0x25aa}, {0xa8, 0x25fb}, {0xd8, 0x27a2}, {0xdf, 0x2190}, {0xe0, 0x2192}, {0xe1, 0x2191}, {0xe2, 0x2193},
    {0xe8, 0x2794}, {0xf0, 0x21e8}, {0xfb, 0x2717}, {0xfc, 0x2714}, {0xfd, 0x2612}, {0xfe, 0x2611},
};

static const symbol wingdings2[] = {
    {0x4f, 0x2717}, {0x50, 0x2713}, {0x52, 0x2611}, {0x54, 0x2612}, {0x97, 0x25cf}, {0xa3, 0x25a1},
};

static const symbol wingdings3[] = {
    {0x21, 0x2190}, {0x22, 0x2192}, {0x23, 0x2191}, {0x24, 0x2193}, {0x75, 0x25b6}, {0x7d, 0x25b6},
};

static const symbol webdings[] = {
    {0x33, 0x25c0}, {0x34, 0x25b6}, {0x35, 0x25b2}, {0x36, 0x25bc},
    {0x61, 0x2714}, {0x67, 0x25a0}, {0x6e, 0x25cf}, {0x72, 0x2716},
};

// The Unicode of a symbol font's character, 0 to keep it in that font. The
// code is a byte, or the byte at U+F000.
static int symbol_to_unicode(const char* font, int c) {
    static const struct {
        const char* name;
        const symbol* map;
        int n;
    } fonts[] = {
        {"Symbol", symbol_font, nelem(symbol_font)},    {"Wingdings", wingdings, nelem(wingdings)},
        {"Wingdings 2", wingdings2, nelem(wingdings2)}, {"Wingdings 3", wingdings3, nelem(wingdings3)},
        {"Webdings", webdings, nelem(webdings)},
    };
    int i, k;
    if (c >= 0xf000 && c <= 0xf0ff) c -= 0xf000;
    if (!font || c > 0xff) return 0;
    for (i = 0; i < (int)nelem(fonts); i++) {
        if (fz_strcasecmp(font, fonts[i].name)) continue;
        for (k = 0; k < fonts[i].n; k++)
            if (fonts[i].map[k].code == c) return fonts[i].map[k].rune;
        // digits and punctuation of Symbol are where Unicode has them
        if (fonts[i].map == symbol_font && c >= 0x20 && c < 0x40) return c;
        return 0;
    }
    return 0;
}

/* numbering */

static int cmp_int_id(const void* a, const void* b) {
    int x = *(const int*)a, y = *(const int*)b;
    return x < y ? -1 : x > y;
}

// id is the first member of abstract_num and num_def
static void* find_by_id(void* items, int n, size_t size, int id) {
    return n ? bsearch(&id, items, n, size, cmp_int_id) : NULL;
}

static int cmp_style_link(const void* a, const void* b) {
    return strcmp((*(abstract_num* const*)a)->style_link, (*(abstract_num* const*)b)->style_link);
}

static int level_index(fz_context* ctx, fz_xml* node) {
    const char* v = att(ctx, node, "ilvl");
    int n = v ? fz_atoi(v) : -1;
    return n >= 0 && n < NUM_LEVELS ? n : -1;
}

// the levels of an abstractNum with numStyleLink are those of the numbering the
// style stands for
static abstract_num* follow_style_link(fz_context* ctx, docx* d, abstract_num* a, abstract_num** linked,
                                       int num_linked) {
    abstract_num* cur = a;
    int depth;
    for (depth = 0; depth < 8 && cur->num_style_link; depth++) {
        style* s = find_style(d, cur->num_style_link);
        abstract_num* next = NULL;
        if (s) {
            num_def* num;
            resolve_style(ctx, d, s);
            num = find_by_id(d->nums, d->num_nums, sizeof(num_def), s->p.num_id);
            if (num) next = num->abs;
        }
        if (!next || next == cur) {
            abstract_num key, *kp = &key, **found = NULL;
            key.style_link = cur->num_style_link;
            if (num_linked) found = bsearch(&kp, linked, num_linked, sizeof *linked, cmp_style_link);
            next = found ? *found : NULL;
        }
        if (!next || next == a) break;
        cur = next;
    }
    return cur;
}

static void load_numbering(fz_context* ctx, docx* d) {
    fz_xml* root = fz_xml_root(d->numbering_xml);
    fz_xml *node, *child;
    abstract_num** linked = NULL;
    int i, n = 0, num_linked = 0;

    for (node = fz_xml_find_down(root, "abstractNum"); node && n < MAX_NUMS;
         node = fz_xml_find_next(node, "abstractNum"))
        n++;
    if (!n) return;
    d->abstracts = fz_malloc_array(ctx, n, abstract_num);
    memset(d->abstracts, 0, n * sizeof(abstract_num));
    for (node = fz_xml_find_down(root, "abstractNum"); node && d->num_abstracts < n;
         node = fz_xml_find_next(node, "abstractNum")) {
        abstract_num* a = &d->abstracts[d->num_abstracts];
        const char* id = att(ctx, node, "abstractNumId");
        if (!id) continue;
        a->id = fz_atoi(id);
        a->node = node;
        a->style_link = child_val(ctx, node, "styleLink");
        a->num_style_link = child_val(ctx, node, "numStyleLink");
        for (child = fz_xml_find_down(node, "lvl"); child; child = fz_xml_find_next(child, "lvl")) {
            int l = level_index(ctx, child);
            if (l >= 0) a->levels[l] = child;
        }
        d->num_abstracts++;
    }
    qsort(d->abstracts, d->num_abstracts, sizeof(abstract_num), cmp_int_id);

    for (n = 0, node = fz_xml_find_down(root, "num"); node && n < MAX_NUMS; node = fz_xml_find_next(node, "num")) n++;
    if (n) {
        d->nums = fz_malloc_array(ctx, n, num_def);
        memset(d->nums, 0, n * sizeof(num_def));
    }
    for (node = fz_xml_find_down(root, "num"); node && d->num_nums < n; node = fz_xml_find_next(node, "num")) {
        num_def* num = &d->nums[d->num_nums];
        const char* id = att(ctx, node, "numId");
        const char* aid = child_val(ctx, node, "abstractNumId");
        if (!id || !aid) continue;
        num->id = fz_atoi(id);
        num->abs = find_by_id(d->abstracts, d->num_abstracts, sizeof(abstract_num), fz_atoi(aid));
        if (!num->abs) continue;
        for (i = 0; i < NUM_LEVELS; i++) num->start[i] = UNSET;
        for (child = fz_xml_find_down(node, "lvlOverride"); child; child = fz_xml_find_next(child, "lvlOverride")) {
            int l = level_index(ctx, child);
            const char* start = child_val(ctx, child, "startOverride");
            if (l < 0) continue;
            if (start) num->start[l] = (int)number(start, 0, MAX_COUNTER);
            num->levels[l] = fz_xml_find_down(child, "lvl");
        }
        d->num_nums++;
    }
    qsort(d->nums, d->num_nums, sizeof(num_def), cmp_int_id);

    linked = fz_malloc_array(ctx, d->num_abstracts, abstract_num*);
    fz_try(ctx) {
        for (i = 0; i < d->num_abstracts; i++)
            if (d->abstracts[i].style_link) linked[num_linked++] = &d->abstracts[i];
        qsort(linked, num_linked, sizeof *linked, cmp_style_link);
        for (i = 0; i < d->num_abstracts; i++)
            d->abstracts[i].target = follow_style_link(ctx, d, &d->abstracts[i], linked, num_linked);
    }
    fz_always(ctx) fz_free(ctx, linked);
    fz_catch(ctx) fz_rethrow(ctx);
}

static fz_xml* num_level(num_def* num, int ilvl) {
    return num->levels[ilvl] ? num->levels[ilvl] : num->abs->target->levels[ilvl];
}

static int level_start(fz_context* ctx, num_def* num, int ilvl) {
    if (num->start[ilvl] != UNSET) return num->start[ilvl];
    return (int)number(child_val(ctx, num_level(num, ilvl), "start"), 0, MAX_COUNTER);
}

// advances the counter of a level and restarts the ones below it
static void count_item(fz_context* ctx, num_def* num, int ilvl) {
    abstract_num* a = num->abs->target;
    unsigned bit = 1u << ilvl;
    int j;

    if ((num->start[ilvl] != UNSET || num->levels[ilvl]) && !(num->applied & bit)) {
        num->applied |= bit;
        a->started &= ~bit;
    }
    if (a->started & bit)
        a->counters[ilvl] = fz_mini(a->counters[ilvl] + 1, MAX_COUNTER);
    else
        a->counters[ilvl] = level_start(ctx, num, ilvl);
    a->started |= bit;

    for (j = ilvl + 1; j < NUM_LEVELS; j++) {
        // lvlRestart n: after an item of one of the first n levels; 0: never
        const char* v = child_val(ctx, num_level(num, j), "lvlRestart");
        if (!v || ilvl < fz_atoi(v)) a->started &= ~(1u << j);
    }
}

static void append(char* out, size_t cap, const char* s) {
    if (strlen(out) + strlen(s) < cap) strcat(out, s);
}

static void append_rune(char* out, size_t cap, int c) {
    char utf[8];
    utf[fz_runetochar(utf, c)] = 0;
    append(out, cap, utf);
}

static const int cjk_digits[10] = {0x3007, 0x4e00, 0x4e8c, 0x4e09, 0x56db, 0x4e94, 0x516d, 0x4e03, 0x516b, 0x4e5d};

// 105 is 一百零五, in Japanese 百五
static void chinese_number(char* out, size_t cap, int n, int japanese) {
    static const int units[5] = {10000, 1000, 100, 10, 1};
    static const int names[5] = {0x4e07, 0x5343, 0x767e, 0x5341, 0};
    int i, started = 0, zero = 0;
    for (i = 0; i < 5; i++) {
        int digit = (n / units[i]) % 10;
        if (!digit) {
            zero = started;
            continue;
        }
        if (zero && !japanese) append_rune(out, cap, 0x96f6);
        zero = 0;
        // 十一, not 一十一
        if (!(digit == 1 && ((units[i] == 10 && !started) || (japanese && units[i] > 1 && units[i] < 10000))))
            append_rune(out, cap, cjk_digits[digit]);
        if (names[i]) append_rune(out, cap, names[i]);
        started = 1;
    }
}

static void format_number(char* out, size_t cap, const char* fmt, int n) {
    char buf[64];
    out[0] = 0;
    if (!fmt) fmt = "decimal";
    if (!strcmp(fmt, "none")) return;
    fz_snprintf(buf, sizeof buf, "%d", n);
    if (!strcmp(fmt, "decimalZero")) {
        if (n < 10) append(out, cap, "0");
    } else if ((!strcmp(fmt, "lowerLetter") || !strcmp(fmt, "upperLetter")) && n > 0 && n <= 26 * 30) {
        // a .. z, aa .. zz, aaa ..
        int i, c = (fmt[0] == 'u' ? 'A' : 'a') + (n - 1) % 26;
        for (i = 0; i <= (n - 1) / 26; i++) append_rune(out, cap, c);
        return;
    } else if ((!strcmp(fmt, "lowerRoman") || !strcmp(fmt, "upperRoman")) && n > 0 && n < 4000) {
        static const struct {
            int value;
            const char* s;
        } roman[] = {{1000, "m"}, {900, "cm"}, {500, "d"}, {400, "cd"}, {100, "c"}, {90, "xc"}, {50, "l"},
                     {40, "xl"},  {10, "x"},   {9, "ix"},  {5, "v"},    {4, "iv"},  {1, "i"}};
        int i;
        char* p;
        for (i = 0; i < (int)nelem(roman); i++)
            for (; n >= roman[i].value; n -= roman[i].value) append(out, cap, roman[i].s);
        if (fmt[0] == 'u')
            for (p = out; *p; p++) *p = (char)fz_toupper(*p);
        return;
    } else if (!strcmp(fmt, "ordinal")) {
        const char* suffix = "th";
        if (n % 100 < 11 || n % 100 > 13) {
            if (n % 10 == 1)
                suffix = "st";
            else if (n % 10 == 2)
                suffix = "nd";
            else if (n % 10 == 3)
                suffix = "rd";
        }
        append(out, cap, buf);
        append(out, cap, suffix);
        return;
    } else if (!strcmp(fmt, "decimalEnclosedCircle") && n >= 1 && n <= 20) {
        append_rune(out, cap, 0x2460 + n - 1);
        return;
    } else if (!strcmp(fmt, "ideographDigital")) {
        const char* p;
        for (p = buf; *p; p++) append_rune(out, cap, cjk_digits[*p - '0']);
        return;
    } else if ((!strcmp(fmt, "chineseCounting") || !strcmp(fmt, "chineseCountingThousand") ||
                !strcmp(fmt, "japaneseCounting")) &&
               n > 0 && n < 100000) {
        chinese_number(out, cap, n, fmt[0] == 'j');
        return;
    }
    append(out, cap, buf);
}

// lvlText with %1 .. %9 replaced by the counters; symbol characters mapped.
// Returns 0 if some character stays in the symbol font.
static int marker_text(fz_context* ctx, num_def* num, int ilvl, const char* font, char* out, size_t cap) {
    fz_xml* level = num_level(num, ilvl);
    const char* s = child_val(ctx, level, "lvlText");
    int legal = on_off(ctx, level, "isLgl") == 1;
    int c, mapped = 1, runes = 0;

    out[0] = 0;
    while (s && *s && runes++ < 64) {
        s += fz_chartorune(&c, s);
        if (c == '%' && *s >= '1' && *s <= '9') {
            int l = *s++ - '1';
            const char* fmt = child_val(ctx, num_level(num, l), "numFmt");
            abstract_num* a = num->abs->target;
            char value[64];
            int n = (a->started & (1u << l)) ? a->counters[l] : level_start(ctx, num, l);
            if (legal && (!fmt || strcmp(fmt, "decimalZero"))) fmt = "decimal";
            if (fmt && !strcmp(fmt, "bullet")) continue;
            format_number(value, sizeof value, fmt, n);
            append(out, cap, value);
            continue;
        }
        {
            int u = symbol_to_unicode(font, c);
            if (u)
                c = u;
            else if (symbol_to_unicode(font, 0x6c) || symbol_to_unicode(font, 0x22))
                mapped = 0;
            if (c >= 32) append_rune(out, cap, c);
        }
    }
    return mapped;
}

/* measuring, to put the text after a marker at its indent */

// the font the layout will pick for the name
static fz_font* load_measure_font(fz_context* ctx, docx* d, const char* name, int bold, int italic) {
    measure_font* f;
    const unsigned char* data;
    fz_font* font = NULL;
    int i, size = 0;

    for (i = 0; i < d->num_fonts; i++) {
        f = &d->fonts[i];
        if (f->bold == bold && f->italic == italic && !strncmp(f->name, name, MAX_FONT_NAME - 1)) return f->font;
    }
    if (d->num_fonts == MAX_MEASURE_FONTS) return d->fonts[0].font;

    fz_var(font);
    fz_try(ctx) {
        data = fz_lookup_builtin_font(ctx, name, bold, italic, &size);
        if (data)
            font = fz_new_font_from_memory(ctx, NULL, data, size, 0, 0);
        else
            font = fz_load_system_font(ctx, name, bold, italic, 0);
        if (!font) {
            data = fz_lookup_builtin_font(ctx, "Charis SIL", bold, italic, &size);
            if (data) font = fz_new_font_from_memory(ctx, NULL, data, size, 0, 0);
        }
    }
    fz_catch(ctx) {
        fz_rethrow_if(ctx, FZ_ERROR_TRYLATER);
        fz_rethrow_if(ctx, FZ_ERROR_SYSTEM);
        fz_report_error(ctx);
    }
    f = &d->fonts[d->num_fonts++];
    fz_strlcpy(f->name, name, sizeof f->name);
    f->bold = bold;
    f->italic = italic;
    f->font = font;
    return font;
}

// advance of a character in ems
static float char_width(fz_context* ctx, fz_font* font, int c) {
    fz_font* used = font;
    int glyph;
    if (!font) return 0.5f;
    glyph = fz_encode_character(ctx, font, c);
    if (!glyph) glyph = fz_encode_character_with_fallback(ctx, font, c, 0, FZ_LANG_UNSET, &used);
    return fz_advance_glyph(ctx, used, glyph, 0);
}

/* links */

static int cmp_rel(const void* a, const void* b) {
    return strcmp(((const rel*)a)->id, ((const rel*)b)->id);
}

static void load_rel_table(fz_context* ctx, rel_table* t, fz_xml* xml) {
    fz_xml* root = fz_xml_root(xml);
    fz_xml* node;
    int n = 0;

    for (node = fz_xml_find_down(root, "Relationship"); node && n < MAX_NUMS;
         node = fz_xml_find_next(node, "Relationship"))
        n++;
    if (!n) return;
    t->items = fz_malloc_array(ctx, n, rel);
    for (node = fz_xml_find_down(root, "Relationship"); node && t->n < n;
         node = fz_xml_find_next(node, "Relationship")) {
        rel* r = &t->items[t->n];
        const char* mode = fz_xml_att(node, "TargetMode");
        r->id = fz_xml_att(node, "Id");
        r->target = fz_xml_att(node, "Target");
        r->external = mode && !strcmp(mode, "External");
        r->media = 0;
        if (r->id && r->target) t->n++;
    }
    qsort(t->items, t->n, sizeof(rel), cmp_rel);
}

static rel* find_rel(rel_table* t, const char* id) {
    rel key;
    if (!id || !t->n) return NULL;
    key.id = id;
    return bsearch(&key, t->items, t->n, sizeof(rel), cmp_rel);
}

// only schemes that are safe to hand to the system, and relative targets
static int safe_url(const char* url) {
    static const char* schemes[] = {"http:", "https:", "mailto:", "ftp:", "file:"};
    const unsigned char* p;
    size_t i;
    if (!url || !url[0] || url[0] == ' ' || strlen(url) >= MAX_URL - 64) return 0;
    for (p = (const unsigned char*)url; *p; p++)
        if (*p < 32) return 0;
    i = strcspn(url, ":/?#\\");
    if (url[i] != ':') return 1;
    for (i = 0; i < nelem(schemes); i++)
        if (has_prefix(url, schemes[i])) return 1;
    return 0;
}

static int cmp_name(const void* a, const void* b) {
    return strcmp(*(char* const*)a, *(char* const*)b);
}

// the number of a bookmark something links to, -1 if nothing does
static int target_index(docx* d, const char* name) {
    char** found;
    if (!name || !d->num_targets) return -1;
    found = bsearch(&name, d->targets, d->num_targets, sizeof *d->targets, cmp_name);
    return found ? (int)(found - d->targets) : -1;
}

// the bookmark a link names, NULL if it leaves the document; "#name" is one too
static const char* bookmark_of(const char* url, const char* anchor) {
    if (url && url[0] == '#') return anchor && anchor[0] ? anchor : url + 1;
    return url && url[0] ? NULL : anchor;
}

// a UNC path as the file: URI the app decodes
static void unc_to_uri(char* uri, const char* path) {
    size_t n = fz_strlcpy(uri, "file:///", MAX_URL);
    for (; *path && n + 4 < MAX_URL; path++) {
        if (*path == '%' || *path == '#')
            n += fz_snprintf(uri + n, MAX_URL - n, "%%%02X", *path);
        else
            uri[n++] = *path;
    }
    uri[n] = 0;
}

// href for a link to url and / or a bookmark; "" if there is none
static void make_href(docx* d, char* href, const char* url, const char* anchor) {
    const char* bookmark = bookmark_of(url, anchor);
    href[0] = 0;
    if (bookmark) {
        int i = target_index(d, bookmark);
        if (i >= 0) fz_snprintf(href, MAX_URL, "#bm%d", i);
    } else if (url && url[0] && safe_url(url)) {
        if (url[0] == '\\' && url[1] == '\\')
            unc_to_uri(href, url);
        else
            fz_strlcpy(href, url, MAX_URL);
        if (anchor && anchor[0] && !strchr(href, '#')) {
            fz_strlcat(href, "#", MAX_URL);
            fz_strlcat(href, anchor, MAX_URL);
        }
    }
}

// The next word of a field instruction, quotes removed. Returns 0 at the end.
static int field_token(const char** s, char* out, size_t cap, int* was_quoted) {
    const char* p = *s;
    size_t n = 0;
    int quoted;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (!*p) return 0;
    quoted = *p == '"';
    if (was_quoted) *was_quoted = quoted;
    if (quoted) p++;
    while (*p && (quoted ? *p != '"' : *p != ' ' && *p != '\t' && *p != '"')) {
        // inside quotes a backslash escapes a quote or a backslash
        if (quoted && *p == '\\' && (p[1] == '"' || p[1] == '\\')) p++;
        if (n + 1 < cap) out[n++] = *p;
        p++;
    }
    if (quoted && *p == '"') p++;
    out[n] = 0;
    *s = p;
    return 1;
}

// HYPERLINK "url" \l "bookmark" \o "tip"
static int parse_hyperlink(const char* instr, char* url, char* anchor) {
    char word[MAX_URL];
    int quoted;
    url[0] = anchor[0] = 0;
    if (!instr || !field_token(&instr, word, sizeof word, NULL) || fz_strcasecmp(word, "HYPERLINK")) return 0;
    while (field_token(&instr, word, sizeof word, &quoted)) {
        // a quoted UNC path starts with a backslash too
        if (!quoted && word[0] == '\\') {
            int sw = word[1];
            if ((sw == 'l' || sw == 'o' || sw == 't') && field_token(&instr, word, sizeof word, NULL) && sw == 'l')
                fz_strlcpy(anchor, word, MAX_URL);
        } else if (!url[0])
            fz_strlcpy(url, word, MAX_URL);
    }
    return 1;
}

static void add_target(fz_context* ctx, docx* d, const char* name) {
    if (!name || !name[0] || d->num_targets >= MAX_BOOKMARK_LINKS) return;
    if (d->num_targets == d->max_targets) {
        int max = d->max_targets ? d->max_targets * 2 : 64;
        d->targets = fz_realloc_array(ctx, d->targets, max, char*);
        d->max_targets = max;
    }
    d->targets[d->num_targets] = fz_strdup(ctx, name);
    d->num_targets++;
}

// fldChar and instrText. The instruction is complete at "separate" (or "end"):
// returns the field then.
static field* field_char(fz_context* ctx, docx* d, fz_xml* node) {
    if (fz_xml_is_tag(node, "instrText")) {
        const char* s = fz_xml_text(fz_xml_down(node));
        field* f = d->field_depth > 0 && d->field_depth <= MAX_FIELDS ? &d->fields[d->field_depth - 1] : NULL;
        if (f && !f->separated && s) {
            fz_strlcat(f->instr, s, sizeof f->instr);
        }
        return NULL;
    } else {
        const char* type = att(ctx, node, "fldCharType");
        field* f = NULL;
        if (!type) return NULL;
        if (!strcmp(type, "begin")) {
            if (d->field_depth < MAX_FIELDS) {
                f = &d->fields[d->field_depth];
                f->instr[0] = f->href[0] = 0;
                f->separated = 0;
                d->unseparated++;
            }
            if (d->field_depth < MAX_DEPTH) d->field_depth++;
            return NULL;
        }
        if (d->field_depth <= 0) return NULL;
        if (d->field_depth <= MAX_FIELDS) {
            f = &d->fields[d->field_depth - 1];
            if (f->separated)
                f = NULL;
            else {
                f->separated = 1;
                d->unseparated--;
            }
        }
        if (!strcmp(type, "end")) d->field_depth--;
        return f;
    }
}

// where a w:hyperlink's relationship points, NULL if nowhere
static const char* link_target(fz_context* ctx, docx* d, fz_xml* node) {
    rel* found = find_rel(d->rels, fz_xml_att_alt(node, "r:id", "id"));
    return found && (found->external || (found->target && found->target[0] == '#')) ? found->target : NULL;
}

// finds the bookmarks the links of a part name
static void collect_targets(fz_context* ctx, docx* d, fz_xml* node, int depth) {
    fz_xml* child;

    if (depth > MAX_DEPTH) return;
    for (child = fz_xml_down(node); child; child = fz_xml_next(child)) {
        const char* instr = NULL;
        if (fz_xml_is_tag(child, "hyperlink"))
            add_target(ctx, d, bookmark_of(link_target(ctx, d, child), att(ctx, child, "anchor")));
        else if (fz_xml_is_tag(child, "fldSimple"))
            instr = att(ctx, child, "instr");
        else if (fz_xml_is_tag(child, "fldChar") || fz_xml_is_tag(child, "instrText")) {
            field* f = field_char(ctx, d, child);
            instr = f ? f->instr : NULL;
        }
        if (instr && parse_hyperlink(instr, d->url, d->anchor)) add_target(ctx, d, bookmark_of(d->url, d->anchor));
        collect_targets(ctx, d, child, depth + 1);
    }
}

static const char* current_href(docx* d) {
    int i;
    if (d->note_link) return d->note_link;
    for (i = fz_mini(d->field_depth, MAX_FIELDS) - 1; i >= 0; i--)
        if (d->fields[i].separated && d->fields[i].href[0]) return d->fields[i].href;
    return d->link;
}

// an anchor for the next paragraph
static void add_pending(docx* d, const char* prefix, int n) {
    if (d->num_pending < MAX_PENDING) fz_snprintf(d->pending[d->num_pending++], 16, "%s%d", prefix, n);
}

/* paragraphs */

static void close_span(fz_context* ctx, paragraph* pa) {
    if (pa->in_span) fz_write_string(ctx, pa->d->out, "</span>");
    pa->in_span = 0;
    pa->span[0] = 0;
}

static void close_link(fz_context* ctx, paragraph* pa) {
    close_span(ctx, pa);
    if (pa->in_link) fz_write_string(ctx, pa->d->out, "</a>");
    pa->in_link = 0;
    pa->href[0] = 0;
}

static void set_link(fz_context* ctx, paragraph* pa, const char* href) {
    if (!href) href = "";
    if (!strcmp(href, pa->href)) return;
    close_link(ctx, pa);
    if (href[0]) {
        fz_write_string(ctx, pa->d->out, "<a href=\"");
        write_escaped(ctx, pa->d->out, href);
        fz_write_string(ctx, pa->d->out, "\">");
        fz_strlcpy(pa->href, href, sizeof pa->href);
        pa->in_link = 1;
    }
}

static void write_anchors(fz_context* ctx, docx* d) {
    int i;
    for (i = 0; i < d->num_pending; i++) fz_write_printf(ctx, d->out, "<span id=\"%s\"></span>", d->pending[i]);
    d->num_pending = 0;
}

static void set_span(fz_context* ctx, paragraph* pa, const char* css) {
    if (!strcmp(css, pa->span)) return;
    close_span(ctx, pa);
    if (css[0]) {
        fz_write_printf(ctx, pa->d->out, "<span style=\"%s\">", css);
        fz_strlcpy(pa->span, css, sizeof pa->span);
        pa->in_span = 1;
    }
}

static void border_css(char* css, const para_props* p) {
    static const char* sides[4] = {"top", "right", "bottom", "left"};
    int i;
    for (i = 0; i < 4; i++) {
        const border* b = &p->borders[i];
        if (!b->set || !b->css) continue;
        css_add(css, "border-%s-style:%s;border-%s-width:%gpt;", sides[i], b->css, sides[i], b->width);
        css_add(css, "border-%s-color:#%06x;padding-%s:%gpt;", sides[i], b->color < 0 ? 0 : b->color, sides[i],
                b->space);
    }
}

static float indent(float twips_value, float chars, float size) {
    if (chars != NO_VALUE) return chars * size;
    return (twips_value == NO_VALUE) ? 0 : twips_value;
}

static void open_paragraph(fz_context* ctx, paragraph* pa);
static void write_text(fz_context* ctx, paragraph* pa, const run_props* r, const char* s);

typedef struct {
    char text[256];
    run_props r;
    float shift; // of the marker's start, for right and center aligned markers
    float gap;   // to the text
    int space;
} marker;

static int is_east_asian(int c);

// counts the item and lays out its marker. left and first are the indents.
static void make_marker(fz_context* ctx, paragraph* pa, marker* m, float left, float first) {
    docx* d = pa->d;
    fz_xml* level = num_level(pa->num, pa->ilvl);
    const char* fmt = child_val(ctx, level, "numFmt");
    const char* suff = child_val(ctx, level, "suff");
    const char* jc = child_val(ctx, level, "lvlJc");
    const char* s;
    float width = 0, start, pos;
    int c;

    count_item(ctx, pa->num, pa->ilvl);
    m->r = pa->mark;
    apply_run_props(ctx, d, &m->r, fz_xml_find_down(level, "rPr"));
    m->r.vanish = 0;
    if (fz_xml_find_down(level, "lvlPicBulletId")) {
        fz_strlcpy(m->text, "\xe2\x80\xa2", sizeof m->text);
        m->r.font = pa->base.font;
    } else if (marker_text(ctx, pa->num, pa->ilvl, m->r.font, m->text, sizeof m->text)) {
        // the characters were mapped out of a symbol font
        if (symbol_to_unicode(m->r.font, 0x6c) || symbol_to_unicode(m->r.font, 0x22)) m->r.font = pa->base.font;
    }
    if (fmt && !strcmp(fmt, "none") && !m->text[0]) return;

    for (s = m->text; *s;) {
        const char* name;
        s += fz_chartorune(&c, s);
        name = m->r.font_ea && is_east_asian(c) ? m->r.font_ea : m->r.font;
        width += char_width(ctx, load_measure_font(ctx, d, name, m->r.b == 1, m->r.i == 1), c) * font_size(&m->r);
    }
    if (jc && (!strcmp(jc, "right") || !strcmp(jc, "end")))
        m->shift = -width;
    else if (jc && !strcmp(jc, "center"))
        m->shift = -width / 2;

    if (!m->text[0] || (suff && !strcmp(suff, "nothing"))) return;
    if (suff && !strcmp(suff, "space")) {
        m->space = 1;
        return;
    }
    // a tab: to the hanging indent, else to the next tab stop
    start = left + first;
    pos = start + m->shift + width;
    if (first < 0 && pos < left - 0.5f)
        m->gap = left - pos;
    else
        m->gap = (floorf(fz_max(pos, 0) / TAB_STOP) + 1) * TAB_STOP - pos;
}

static void write_marker(fz_context* ctx, paragraph* pa, const marker* m) {
    docx* d = pa->d;
    if (!m->text[0]) return;
    write_text(ctx, pa, &m->r, m->text);
    close_link(ctx, pa);
    if (m->space)
        fz_write_byte(ctx, d->out, ' ');
    else if (m->gap > 0.1f) {
        // em spaces filling the gap, no larger than the text: a user's line
        // spacing overrides inline line heights
        float em = char_width(ctx, load_measure_font(ctx, d, pa->base.font, pa->base.b == 1, pa->base.i == 1), 0x2003);
        float size = pa->base.size > 0 ? pa->base.size : 10;
        int i, n;
        if (em <= 0) em = 1;
        n = fz_clampi((int)ceilf(m->gap / (em * size)), 1, 256);
        fz_write_printf(ctx, d->out, "<span style=\"white-space:pre;font-size:%gpt\">", m->gap / (em * n));
        for (i = 0; i < n; i++) fz_write_string(ctx, d->out, "&#8195;");
        fz_write_string(ctx, d->out, "</span>");
    }
}

static void open_paragraph(fz_context* ctx, paragraph* pa) {
    docx* d = pa->d;
    para_props* p = &pa->p;
    run_props* r = &pa->base;
    char css[CSS_LEN];
    const char* align = NULL;
    float left, right, first, before, after, size = r->size;
    int again = pa->opened; // the rest of a paragraph after a page break
    int jc = p->jc, bidi = p->bidi == 1;
    int broke, numbered = pa->num && !again;
    marker m;

    if (pa->is_open) return;
    memset(&m, 0, sizeof m);

    css[0] = 0;
    run_css(css, r, r->font, &d->body, d->body.font);

    if (jc == JC_CENTER)
        align = "center";
    else if (jc == JC_JUSTIFY)
        align = "justify";
    // "left" and "right" mean leading and trailing, as Word writes them
    else if (jc == JC_END || jc == JC_RIGHT)
        align = bidi ? "left" : "right";
    else if (bidi)
        align = "right";
    if (align) css_add(css, "text-align:%s;", align);
    if (bidi) css_add(css, "direction:rtl;");

    left = indent(p->left, p->left_chars, size);
    right = indent(p->right, p->right_chars, size);
    first = indent(p->first_line, p->first_chars, size);
    if (numbered) make_marker(ctx, pa, &m, left, first);
    // a table isn't broken apart
    broke = !d->table_depth && (d->page_break || (p->page_break_before == 1 && !again)) && d->has_content;
    if (broke) d->prev_after = 0;
    // Word adds the space after one paragraph to the space before the next;
    // the layout keeps the larger of two margins
    before = again ? 0 : d->prev_after + pa->space_before;
    after = pa->space_after;
    d->prev_after = after;
    if (before || after || left || right)
        css_add(css, "margin:%gpt %gpt %gpt %gpt;", before, bidi ? left : right, after, bidi ? right : left);
    if (!again && first + m.shift != 0) css_add(css, "text-indent:%gpt;", first + m.shift);

    if (p->line_rule == LINE_EXACT)
        css_add(css, "line-height:%gpt;", p->line);
    else if (p->line_rule == LINE_AT_LEAST)
        css_add(css, "line-height:%gpt;", fz_max(p->line, size * SINGLE_LINE));
    else if (p->line_rule == LINE_AUTO && p->line > 0 && p->line != 1)
        css_add(css, "line-height:%g;", p->line * SINGLE_LINE);

    if (p->shading >= 0) css_add(css, "background-color:#%06x;", p->shading);
    border_css(css, p);

    // an outline entry needs a heading element, once per paragraph
    pa->tag = "p";
    if (pa->level && !again) {
        static const char* headings[] = {"h1", "h2", "h3", "h4", "h5", "h6"};
        pa->tag = headings[pa->level - 1];
    }
    // the layout ignores page-break-before, so break after an empty block
    if (broke) fz_write_string(ctx, d->out, "<div style=\"page-break-after:always\"></div>\n");
    d->page_break = 0;
    d->has_content = 1;

    fz_write_printf(ctx, d->out, "<%s", pa->tag);
    if (css[0]) fz_write_printf(ctx, d->out, " style=\"%s\"", css);
    fz_write_byte(ctx, d->out, '>');
    pa->is_open = pa->opened = 1;
    write_anchors(ctx, d);
    if (numbered) write_marker(ctx, pa, &m);
}

static void close_paragraph(fz_context* ctx, paragraph* pa) {
    if (!pa->is_open) return;
    close_link(ctx, pa);
    fz_write_printf(ctx, pa->d->out, "</%s>\n", pa->tag);
    pa->is_open = 0;
}

static int is_east_asian(int c) {
    return (c >= 0x2e80 && c <= 0x9fff) || (c >= 0xac00 && c <= 0xd7ff) || (c >= 0xf900 && c <= 0xfaff) ||
           (c >= 0xfe30 && c <= 0xfe4f) || (c >= 0xff00 && c <= 0xffef) || (c >= 0x20000 && c <= 0x3ffff);
}

// opens the paragraph and the span for text of the given properties
static void begin_text(fz_context* ctx, paragraph* pa, const run_props* r, const char* font) {
    char css[CSS_LEN];
    css[0] = 0;
    run_css(css, r, font, &pa->base, pa->base.font);
    if (r->vert == VERT_SUPER)
        css_add(css, "vertical-align:super;");
    else if (r->vert == VERT_SUB)
        css_add(css, "vertical-align:sub;");
    else if (r->has_position && r->position)
        css_add(css, "vertical-align:%gpt;", r->position);
    open_paragraph(ctx, pa);
    // a marker is never part of a link
    set_link(ctx, pa, current_href(pa->d));
    set_span(ctx, pa, css);
}

static const char* latin_font(const run_props* r) {
    return r->rtl == 1 && r->font_cs ? r->font_cs : r->font;
}

// text of a run, with East Asian characters in their own font
static void write_text(fz_context* ctx, paragraph* pa, const run_props* r, const char* s) {
    int c, ea = -1;
    if (!s || !*s) return;
    while (*s) {
        int now;
        s += fz_chartorune(&c, s);
        now = r->font_ea && r->rtl != 1 && is_east_asian(c);
        if (now != ea) {
            ea = now;
            begin_text(ctx, pa, r, ea ? r->font_ea : latin_font(r));
        }
        write_rune(ctx, pa->d->out, r->caps == 1 ? fz_toupper(c) : c);
    }
}

static void write_char(fz_context* ctx, paragraph* pa, const run_props* r, int c, const char* font) {
    begin_text(ctx, pa, r, font ? font : latin_font(r));
    write_rune(ctx, pa->d->out, c);
}

static void write_tab(fz_context* ctx, paragraph* pa, const run_props* r) {
    // a preformatted tab is a fixed gap; in pre-wrap text it is one space
    begin_text(ctx, pa, r, latin_font(r));
    fz_write_string(ctx, pa->d->out, "<span style=\"white-space:pre\">\t</span>");
}

// the number of a note, linked to target, with an anchor to come back to
static void write_note_number(fz_context* ctx, paragraph* pa, const run_props* r, const char* label,
                              const char* target) {
    pa->d->note_link = target;
    write_text(ctx, pa, r, label);
    pa->d->note_link = NULL;
    close_link(ctx, pa);
}

static void add_note_ref(fz_context* ctx, paragraph* pa, const run_props* r, fz_xml* node, int is_endnote) {
    docx* d = pa->d;
    const char* id = att(ctx, node, "id");
    const char* custom = att(ctx, node, "customMarkFollows");
    run_props sup = *r;
    char label[64], target[16];
    int i = d->num_notes, number;

    if (!id || d->note_number || d->num_notes >= MAX_NOTES) return;
    if (d->num_notes == d->max_notes) {
        int max = d->max_notes ? d->max_notes * 2 : 16;
        d->notes = fz_realloc_array(ctx, d->notes, max, note_ref);
        d->max_notes = max;
    }
    // the document has its own mark in the following text: no number
    if (custom && (!strcmp(custom, "0") || !strcmp(custom, "false"))) custom = NULL;
    number = custom ? -1 : d->note_start[is_endnote] + (is_endnote ? d->num_endnotes++ : d->num_footnotes++);
    d->notes[i].id = id;
    d->notes[i].is_endnote = is_endnote;
    d->notes[i].number = number;
    d->num_notes++;

    if (custom) return;
    sup.vert = VERT_SUPER;
    format_number(label, sizeof label, d->note_fmt[is_endnote], number);
    open_paragraph(ctx, pa);
    close_link(ctx, pa);
    fz_write_printf(ctx, d->out, "<span id=\"ntref%d\"></span>", i);
    fz_snprintf(target, sizeof target, "#nt%d", i);
    write_note_number(ctx, pa, &sup, label, target);
}

/* AlternateContent */

// is there anything in the element that would show
static int has_content(fz_xml* node, int depth) {
    fz_xml* child;
    if (depth > MAX_DEPTH) return 0;
    for (child = fz_xml_down(node); child; child = fz_xml_next(child)) {
        if (fz_xml_is_tag(child, "t")) {
            const char* s = fz_xml_text(fz_xml_down(child));
            if (s && s[0]) return 1;
        }
        if (fz_xml_is_tag(child, "blip") || fz_xml_is_tag(child, "imagedata") || fz_xml_is_tag(child, "sym") ||
            has_content(child, depth + 1))
            return 1;
    }
    return 0;
}

// the one branch of mc:AlternateContent to read: the fallback is the plainer
// one, but it may be empty
static fz_xml* alternate_branch(fz_xml* node) {
    fz_xml* fallback = fz_xml_find_down(node, "Fallback");
    fz_xml* choice = fz_xml_find_down(node, "Choice");
    if (!choice || (fallback && has_content(fallback, 0))) return fallback;
    return choice;
}

/* images */

static const char* entry_name(fz_context* ctx, fz_archive* arch, const char* path, char* buf, size_t size);
static void part_path(char* path, size_t size, const char* dir, const char* target);

// an entry of the package, NULL if missing, broken or too big
static fz_buffer* read_image(fz_context* ctx, docx* d, const char* path) {
    fz_stream* stm = NULL;
    fz_buffer* buf = NULL;
    unsigned char chunk[4 * 1024];
    char tmp[1100];
    size_t n;

    fz_var(stm);
    fz_var(buf);
    fz_try(ctx) {
        const char* name = entry_name(ctx, d->arch, path, tmp, sizeof tmp);
        if (fz_has_archive_entry(ctx, d->arch, name)) {
            stm = fz_open_archive_entry(ctx, d->arch, name);
            buf = fz_new_buffer(ctx, sizeof chunk);
            while ((n = fz_read(ctx, stm, chunk, sizeof chunk)) > 0) {
                d->image_bytes += n;
                if (buf->len + n > MAX_IMAGE_SIZE || d->image_bytes > MAX_IMAGE_TOTAL)
                    fz_throw(ctx, FZ_ERROR_LIMIT, "image too big");
                fz_append_data(ctx, buf, chunk, n);
            }
        }
    }
    fz_always(ctx) fz_drop_stream(ctx, stm);
    fz_catch(ctx) {
        fz_drop_buffer(ctx, buf);
        fz_rethrow_if(ctx, FZ_ERROR_TRYLATER);
        fz_rethrow_if(ctx, FZ_ERROR_SYSTEM);
        fz_report_error(ctx);
        buf = NULL;
    }
    return buf;
}

// 0 if the layout can't decode it (EMF, WMF, garbage)
static int image_size(fz_context* ctx, fz_buffer* buf, int* w, int* h) {
    fz_image* img = NULL;
    fz_var(img);
    *w = *h = 0;
    fz_try(ctx) {
        img = fz_new_image_from_buffer(ctx, buf);
        if (img->w > 0 && img->h > 0 && (int64_t)img->w * img->h <= MAX_PIXELS) {
            *w = img->w;
            *h = img->h;
        }
    }
    fz_always(ctx) fz_drop_image(ctx, img);
    fz_catch(ctx) {
        fz_rethrow_if(ctx, FZ_ERROR_TRYLATER);
        fz_rethrow_if(ctx, FZ_ERROR_SYSTEM);
        fz_report_error(ctx);
    }
    return *w > 0;
}

static media* add_media(fz_context* ctx, docx* d) {
    media* m;
    if (d->num_media == d->max_media) {
        int max = d->max_media ? d->max_media * 2 : 16;
        d->media = fz_realloc_array(ctx, d->media, max, media);
        d->max_media = max;
    }
    m = &d->media[d->num_media++];
    memset(m, 0, sizeof *m);
    return m;
}

// hands the image to the layout, under a name or kept for data: URIs
static void keep_image(fz_context* ctx, docx* d, media* m, fz_buffer* buf, const char* ext) {
    if (d->store) {
        fz_snprintf(m->src, sizeof m->src, "docx-img%d%s", (int)(m - d->media), ext);
        fz_tree_archive_add_buffer(ctx, d->store, m->src, buf);
    } else
        m->buf = fz_keep_buffer(ctx, buf);
}

// the picture a relationship names, read once
static media* load_media(fz_context* ctx, docx* d, rel* found, int svg) {
    char path[1024];
    fz_buffer* buf = NULL;
    media* m;
    int i;

    if (found->media) return &d->media[found->media - 1];
    part_path(path, sizeof path, d->rels->dir, found->target);
    for (i = 0; i < d->num_media; i++) {
        if (d->media[i].path && !strcmp(d->media[i].path, path)) {
            found->media = i + 1;
            return &d->media[i];
        }
    }
    if (d->num_media >= MAX_MEDIA) return NULL;
    m = add_media(ctx, d);
    m->path = fz_strdup(ctx, path);
    found->media = d->num_media;

    fz_var(buf);
    fz_try(ctx) {
        buf = read_image(ctx, d, path);
        if (!buf && strchr(path, '%')) buf = read_image(ctx, d, fz_urldecode(path));
        if (buf && svg) {
            // the size comes from the document
            if (d->store) {
                m->w = m->h = 1;
                keep_image(ctx, d, m, buf, ".svg");
            }
        } else if (buf && image_size(ctx, buf, &m->w, &m->h))
            keep_image(ctx, d, m, buf, "");
    }
    fz_always(ctx) fz_drop_buffer(ctx, buf);
    fz_catch(ctx) fz_rethrow(ctx);
    return m;
}

// a box of the given shape with the picture's description, for one that can't
// be shown
static fz_buffer* placeholder_png(fz_context* ctx, docx* d, float w, float h, const char* label) {
    fz_pixmap* pix = NULL;
    fz_device* dev = NULL;
    fz_text* text = NULL;
    fz_buffer* buf = NULL;
    float scale = fz_min(1, 600 / fz_max(w, h));
    int pw = fz_maxi((int)(w * scale), 2), ph = fz_maxi((int)(h * scale), 2);

    fz_var(pix);
    fz_var(dev);
    fz_var(text);
    fz_var(buf);
    fz_try(ctx) {
        static const float gray[3] = {0.3f, 0.3f, 0.3f};
        unsigned char* row;
        int x, y;

        pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), pw, ph, NULL, 0);
        fz_clear_pixmap_with_value(ctx, pix, 0xf4);
        for (y = 0; y < ph; y++) {
            row = fz_pixmap_samples(ctx, pix) + (size_t)y * fz_pixmap_stride(ctx, pix);
            for (x = 0; x < pw; x++)
                if (x == 0 || y == 0 || x == pw - 1 || y == ph - 1) memset(row + x * 3, 0x99, 3);
        }
        if (label && label[0]) {
            fz_font* font = load_measure_font(ctx, d, "Helvetica", 0, 0);
            float size = 9 * scale, left = 4 * scale, pen = left, line = size * 1.2f;
            const char* p = label;
            int c, n;
            text = fz_new_text(ctx);
            for (n = 0; *p && n < 300 && line < ph && font; n++) {
                int glyph;
                fz_font* used = font;
                float advance;
                p += fz_chartorune(&c, p);
                if (c < 32) c = ' ';
                glyph = fz_encode_character_with_fallback(ctx, font, c, 0, FZ_LANG_UNSET, &used);
                advance = size * fz_advance_glyph(ctx, used, glyph, 0);
                if (pen + advance > pw - left && pen > left) {
                    pen = left;
                    line += size * 1.2f;
                }
                fz_show_glyph(ctx, text, used, fz_make_matrix(size, 0, 0, -size, pen, line), glyph, c, 0, 0,
                              FZ_BIDI_LTR, FZ_LANG_UNSET);
                pen += advance;
            }
            dev = fz_new_draw_device(ctx, fz_identity, pix);
            fz_fill_text(ctx, dev, text, fz_identity, fz_device_rgb(ctx), gray, 1, fz_default_color_params);
            fz_close_device(ctx, dev);
        }
        buf = fz_new_buffer_from_pixmap_as_png(ctx, pix, fz_default_color_params);
    }
    fz_always(ctx) {
        fz_drop_text(ctx, text);
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) fz_rethrow(ctx);
    return buf;
}

// what a drawing or VML shape says about the picture inside it
typedef struct {
    float w, h;   // points, 0 = unknown
    float sx, sy; // a group's units to points
    const char* descr;
    int in_group;
} picture;

static void write_image(fz_context* ctx, paragraph* pa, const run_props* r, const char* id, const char* svg_id,
                        const picture* pic) {
    docx* d = pa->d;
    rel* found = find_rel(d->rels, id);
    float w = pic->w, h = pic->h, scale;
    float max_w = d->cell_width > 0 ? d->cell_width : DEFAULT_TEXT_WIDTH;
    float max_h = d->page_height > 0 ? d->page_height : 648;
    media* m = NULL;

    // a linked picture is never fetched
    if (found && found->external) return;
    if (!found) {
        rel* vector = find_rel(d->rels, svg_id);
        if (vector && !vector->external) m = load_media(ctx, d, vector, 1);
    } else
        m = load_media(ctx, d, found, 0);
    if ((w <= 0 || h <= 0) && m && m->w > 1) {
        w = m->w * 0.75f;
        h = m->h * 0.75f;
    }
    if (w <= 0 || h <= 0) w = h = 72;
    w = bounded(w, 1, 3168);
    h = bounded(h, 1, 3168);
    scale = fz_min(1, fz_min(max_w / w, max_h / h));
    w *= scale;
    h *= scale;

    if (!m || !m->w) {
        fz_buffer* buf;
        if (d->num_placeholders >= MAX_PLACEHOLDERS || d->num_media >= MAX_MEDIA) return;
        d->num_placeholders++;
        buf = placeholder_png(ctx, d, w, h, pic->descr);
        fz_try(ctx) {
            m = add_media(ctx, d);
            m->w = m->h = 1;
            keep_image(ctx, d, m, buf, "");
        }
        fz_always(ctx) fz_drop_buffer(ctx, buf);
        fz_catch(ctx) fz_rethrow(ctx);
    }
    if (m->buf) {
        // every use is a copy in the HTML
        if (d->image_bytes + m->buf->len > MAX_IMAGE_TOTAL) return;
        d->image_bytes += m->buf->len;
    }

    begin_text(ctx, pa, r, latin_font(r));
    fz_write_string(ctx, d->out, "<img src=\"");
    if (m->buf) {
        // the layout tells the formats apart itself
        fz_write_string(ctx, d->out, "data:image/png;base64,");
        fz_write_base64_buffer(ctx, d->out, m->buf, 0);
    } else
        fz_write_string(ctx, d->out, m->src);
    fz_write_printf(ctx, d->out, "\" style=\"width:%gpt;height:%gpt\"/>", w, h);
}

// a length of a VML style: "width:12pt;..."; in a group a bare number
static float vml_length(const char* style, const char* name, float unitless) {
    size_t n = strlen(name);
    const char* s = style;
    while (s) {
        while (*s == ' ' || *s == ';') s++;
        if (!strncmp(s, name, n) && s[n] == ':') {
            char* end = NULL;
            float v = fz_strtof(s + n + 1, &end);
            float unit = unitless;
            if (!strncmp(end, "pt", 2))
                unit = 1;
            else if (!strncmp(end, "in", 2))
                unit = 72;
            else if (!strncmp(end, "px", 2))
                unit = 0.75f;
            else if (!strncmp(end, "cm", 2))
                unit = 72 / 2.54f;
            else if (!strncmp(end, "mm", 2))
                unit = 72 / 25.4f;
            else if (!strncmp(end, "pc", 2))
                unit = 12;
            return bounded(v * unit, 0, 3168);
        }
        s = strchr(s, ';');
    }
    return 0;
}

static float emu(fz_xml* node, const char* name) {
    return number(fz_xml_att(node, name), 0, 1e12f);
}

// the pictures and text boxes of a w:drawing, w:pict or w:object, in order
static void write_drawing(fz_context* ctx, paragraph* pa, const run_props* r, fz_xml* node, picture pic, int show,
                          int depth) {
    fz_xml* child;
    const char* style;

    if (depth > MAX_DEPTH) return;
    if (fz_xml_is_tag(node, "txbxContent")) {
        if (show && pa->num_boxes < MAX_TEXT_BOXES) pa->boxes[pa->num_boxes++] = node;
        return;
    }
    if (fz_xml_is_tag(node, "AlternateContent")) {
        node = alternate_branch(node);
        if (!node) return;
    }
    style = fz_xml_att(node, "style");

    if (fz_xml_is_tag(node, "inline") || fz_xml_is_tag(node, "anchor")) {
        fz_xml* extent = fz_xml_find_down(node, "extent");
        fz_xml* pr = fz_xml_find_down(node, "docPr");
        pic.w = emu(extent, "cx") / EMU_PER_PT;
        pic.h = emu(extent, "cy") / EMU_PER_PT;
        pic.descr = fz_xml_att(pr, "descr");
        if (!pic.descr || !pic.descr[0]) pic.descr = fz_xml_att(pr, "title");
    } else if (fz_xml_is_tag(node, "wgp") || fz_xml_is_tag(node, "grpSp") || fz_xml_is_tag(node, "wpc")) {
        fz_xml* xfrm = fz_xml_find_down(fz_xml_find_down(node, "grpSpPr"), "xfrm");
        fz_xml* ext = fz_xml_find_down(xfrm, "ext");
        fz_xml* inner = fz_xml_find_down(xfrm, "chExt");
        float cx = emu(inner, "cx"), cy = emu(inner, "cy");
        if (cx > 0 && cy > 0) {
            pic.sx = bounded(pic.sx * emu(ext, "cx") / cx, 0, 1e6f);
            pic.sy = bounded(pic.sy * emu(ext, "cy") / cy, 0, 1e6f);
        }
        pic.in_group = 1;
    } else if (pic.in_group && (fz_xml_is_tag(node, "pic") || fz_xml_is_tag(node, "wsp"))) {
        fz_xml* ext = fz_xml_find_down(fz_xml_find_down(fz_xml_find_down(node, "spPr"), "xfrm"), "ext");
        pic.w = emu(ext, "cx") * pic.sx;
        pic.h = emu(ext, "cy") * pic.sy;
    } else if (fz_xml_is_tag(node, "group") && style) {
        const char* size = fz_xml_att(node, "coordsize");
        const char* comma = size ? strchr(size, ',') : NULL;
        float w = vml_length(style, "width", pic.in_group ? pic.sx : 0.75f);
        float h = vml_length(style, "height", pic.in_group ? pic.sy : 0.75f);
        float cw = number(size, 0, 1e9f), ch = comma ? number(comma + 1, 0, 1e9f) : 0;
        pic.sx = w / (cw > 0 ? cw : 1000);
        pic.sy = h / (ch > 0 ? ch : 1000);
        pic.in_group = 1;
    } else if (style) {
        float w = vml_length(style, "width", pic.in_group ? pic.sx : 0.75f);
        float h = vml_length(style, "height", pic.in_group ? pic.sy : 0.75f);
        const char* alt = fz_xml_att(node, "alt");
        if (w > 0 && h > 0) {
            pic.w = w;
            pic.h = h;
        }
        if (alt) pic.descr = alt;
    }

    if (fz_xml_is_tag(node, "blip")) {
        fz_xml* list = fz_xml_find_down(node, "extLst");
        fz_xml* ext;
        const char* svg = NULL;
        const char* id = fz_xml_att_alt(node, "r:embed", "embed");
        for (ext = fz_xml_find_down(list, "ext"); ext && !svg; ext = fz_xml_find_next(ext, "ext"))
            svg = fz_xml_att_alt(fz_xml_find_down(ext, "svgBlip"), "r:embed", "embed");
        if (show && (id || svg)) write_image(ctx, pa, r, id, svg, &pic);
        return;
    }
    if (fz_xml_is_tag(node, "imagedata")) {
        const char* id = fz_xml_att_alt(node, "r:id", "o:relid");
        if (!pic.descr) pic.descr = fz_xml_att(node, "o:title");
        if (show && id) write_image(ctx, pa, r, id, NULL, &pic);
        return;
    }
    for (child = fz_xml_down(node); child; child = fz_xml_next(child))
        write_drawing(ctx, pa, r, child, pic, show, depth + 1);
}

static void write_run_content(fz_context* ctx, paragraph* pa, fz_xml* node, const run_props* r, int depth) {
    fz_xml* child;

    if (depth > MAX_DEPTH) return;
    for (child = fz_xml_down(node); child; child = fz_xml_next(child)) {
        if (fz_xml_is_tag(child, "AlternateContent")) {
            fz_xml* branch = alternate_branch(child);
            if (branch) write_run_content(ctx, pa, branch, r, depth + 1);
            continue;
        }
        if (fz_xml_is_tag(child, "drawing") || fz_xml_is_tag(child, "pict") || fz_xml_is_tag(child, "object")) {
            picture pic = {0, 0, 1 / EMU_PER_PT, 1 / EMU_PER_PT, NULL, 0};
            int show = r->vanish != 1 && !pa->d->unseparated;
            write_drawing(ctx, pa, r, child, pic, show, depth + 1);
            continue;
        }
        if (fz_xml_is_tag(child, "fldChar") || fz_xml_is_tag(child, "instrText")) {
            field* f = field_char(ctx, pa->d, child);
            docx* d = pa->d;
            if (f && parse_hyperlink(f->instr, d->url, d->anchor)) make_href(d, f->href, d->url, d->anchor);
            continue;
        }
        // text inside a field's instruction is not shown
        if (r->vanish == 1 || pa->d->unseparated) continue;
        if (fz_xml_is_tag(child, "t"))
            write_text(ctx, pa, r, fz_xml_text(fz_xml_down(child)));
        else if (fz_xml_is_tag(child, "tab") || fz_xml_is_tag(child, "ptab"))
            write_tab(ctx, pa, r);
        else if (fz_xml_is_tag(child, "br") || fz_xml_is_tag(child, "cr")) {
            const char* type = att(ctx, child, "type");
            if (type && !strcmp(type, "page")) {
                close_paragraph(ctx, pa);
                pa->d->page_break = 1;
                pa->broke = 1;
            } else {
                open_paragraph(ctx, pa);
                fz_write_string(ctx, pa->d->out, "<br/>");
            }
        } else if (fz_xml_is_tag(child, "noBreakHyphen"))
            write_char(ctx, pa, r, 0x2011, NULL);
        else if (fz_xml_is_tag(child, "softHyphen"))
            write_char(ctx, pa, r, 0xad, NULL);
        else if (fz_xml_is_tag(child, "sym")) {
            const char* code = att(ctx, child, "char");
            if (code) {
                int c = (int)strtol(code, NULL, 16);
                const char* font = att(ctx, child, "font");
                int u = symbol_to_unicode(font, c);
                if (u)
                    write_char(ctx, pa, r, u, NULL);
                else if (c >= 32 && c <= 0x10ffff)
                    write_char(ctx, pa, r, c, font);
            }
        } else if (fz_xml_is_tag(child, "footnoteReference"))
            add_note_ref(ctx, pa, r, child, 0);
        else if (fz_xml_is_tag(child, "endnoteReference"))
            add_note_ref(ctx, pa, r, child, 1);
        else if ((fz_xml_is_tag(child, "footnoteRef") || fz_xml_is_tag(child, "endnoteRef")) && pa->d->note_number) {
            char target[16];
            fz_snprintf(target, sizeof target, "#ntref%d", pa->d->note_index);
            write_note_number(ctx, pa, r, pa->d->note_label, target);
        }
    }
}

static void write_run(fz_context* ctx, paragraph* pa, fz_xml* run, int depth) {
    docx* d = pa->d;
    fz_xml* rpr = fz_xml_find_down(run, "rPr");
    run_props r = d->defaults_r;
    style* rs = find_style(d, child_val(ctx, rpr, "rStyle"));
    int i;

    // the table style goes under the paragraph style
    for (i = 0; i < d->num_layers; i++) apply_run_props(ctx, d, &r, fz_xml_find_down(d->layers[i], "rPr"));
    if (pa->style) overlay_run_props(&r, &pa->style->r, 0);
    if (!rs) rs = d->def_char;
    if (rs) {
        resolve_style(ctx, d, rs);
        overlay_run_props(&r, &rs->r, 1);
    }
    apply_run_props(ctx, d, &r, rpr);
    if (d->math_vert) r.vert = d->math_vert;
    if (r.size == 0) r.size = d->body.size;
    if (!r.font) r.font = d->body.font;
    write_run_content(ctx, pa, run, &r, depth);
}

// runs, and the elements that wrap them
static void write_inline(fz_context* ctx, paragraph* pa, fz_xml* node, int depth);

static void add_bookmark(fz_context* ctx, docx* d, fz_xml* node, paragraph* pa) {
    int i = target_index(d, att(ctx, node, "name"));
    if (i < 0) return;
    add_pending(d, "bm", i);
    if (pa && pa->is_open) write_anchors(ctx, d);
}

// the content of a w:hyperlink or a fldSimple
static void write_link(fz_context* ctx, paragraph* pa, fz_xml* node, int depth) {
    docx* d = pa->d;
    const char* outer = d->link;

    d->href[0] = 0;
    if (fz_xml_is_tag(node, "hyperlink"))
        make_href(d, d->href, link_target(ctx, d, node), att(ctx, node, "anchor"));
    else if (parse_hyperlink(att(ctx, node, "instr"), d->url, d->anchor))
        make_href(d, d->href, d->url, d->anchor);

    // a copy: nested links reuse the buffer
    if (d->href[0]) d->link = fz_pool_strdup(ctx, d->pool, d->href);
    write_inline(ctx, pa, node, depth);
    // the next text closes the <a>
    d->link = outer;
}

/* equations, as a line of text */

// does the part of an equation need parentheses to keep its meaning
static int is_compound(fz_xml* node, int depth) {
    fz_xml* child;
    if (depth > MAX_DEPTH) return 0;
    for (child = fz_xml_down(node); child; child = fz_xml_next(child)) {
        if (fz_xml_is_tag(child, "t")) {
            const char* s = fz_xml_text(fz_xml_down(child));
            if (s && (strpbrk(s, "+-=/ ") || strstr(s, "\xe2\x88\x92") || strstr(s, "\xc2\xb1"))) return 1;
        }
        // delimiters are parentheses already
        if (!fz_xml_is_tag(child, "d") && is_compound(child, depth + 1)) return 1;
    }
    return 0;
}

static void write_math_char(fz_context* ctx, paragraph* pa, int c, int vert) {
    run_props r = pa->base;
    r.vert = vert ? vert : pa->d->math_vert;
    write_char(ctx, pa, &r, c, NULL);
}

static void write_math_part(fz_context* ctx, paragraph* pa, fz_xml* node, int vert, int parens, int depth) {
    docx* d = pa->d;
    int outer = d->math_vert;
    if (!node) return;
    if (vert) d->math_vert = vert;
    if (parens) write_math_char(ctx, pa, '(', 0);
    write_inline(ctx, pa, node, depth);
    if (parens) write_math_char(ctx, pa, ')', 0);
    d->math_vert = outer;
}

// the m:chr of a delimiter or operator, def if it has none
static int math_char(fz_xml* pr, const char* tag, int def) {
    const char* v = fz_xml_att_alt(fz_xml_find_down(pr, tag), "m:val", "val");
    int c = def;
    if (v && v[0]) fz_chartorune(&c, v);
    return v && !v[0] ? 0 : c;
}

// returns 0 for the elements that are just their content
static int write_math(fz_context* ctx, paragraph* pa, fz_xml* node, int depth) {
    fz_xml* e = fz_xml_find_down(node, "e");
    fz_xml* sub = fz_xml_find_down(node, "sub");
    fz_xml* sup = fz_xml_find_down(node, "sup");

    if (fz_xml_is_tag(node, "f")) {
        fz_xml* num = fz_xml_find_down(node, "num");
        fz_xml* den = fz_xml_find_down(node, "den");
        write_math_part(ctx, pa, num, 0, is_compound(num, 0), depth);
        write_math_char(ctx, pa, '/', 0);
        write_math_part(ctx, pa, den, 0, is_compound(den, 0), depth);
    } else if (fz_xml_is_tag(node, "sSub") || fz_xml_is_tag(node, "sSup") || fz_xml_is_tag(node, "sSubSup")) {
        write_math_part(ctx, pa, e, 0, 0, depth);
        write_math_part(ctx, pa, sub, VERT_SUB, 0, depth);
        write_math_part(ctx, pa, sup, VERT_SUPER, 0, depth);
    } else if (fz_xml_is_tag(node, "nary")) {
        int c = math_char(fz_xml_find_down(node, "naryPr"), "chr", 0x222b);
        if (c) write_math_char(ctx, pa, c, 0);
        write_math_part(ctx, pa, sub, VERT_SUB, 0, depth);
        write_math_part(ctx, pa, sup, VERT_SUPER, 0, depth);
        write_math_part(ctx, pa, e, 0, 0, depth);
    } else if (fz_xml_is_tag(node, "rad")) {
        write_math_part(ctx, pa, fz_xml_find_down(node, "deg"), VERT_SUPER, 0, depth);
        write_math_char(ctx, pa, 0x221a, 0);
        write_math_part(ctx, pa, e, 0, is_compound(e, 0), depth);
    } else if (fz_xml_is_tag(node, "d")) {
        fz_xml* pr = fz_xml_find_down(node, "dPr");
        int open = math_char(pr, "begChr", '(');
        int close = math_char(pr, "endChr", ')');
        int sep = math_char(pr, "sepChr", '|');
        if (open) write_math_char(ctx, pa, open, 0);
        for (; e; e = fz_xml_find_next(e, "e")) {
            write_math_part(ctx, pa, e, 0, 0, depth);
            if (sep && fz_xml_find_next(e, "e")) write_math_char(ctx, pa, sep, 0);
        }
        if (close) write_math_char(ctx, pa, close, 0);
    } else
        return 0;
    return 1;
}

static void write_inline(fz_context* ctx, paragraph* pa, fz_xml* node, int depth) {
    fz_xml* child;

    if (depth > MAX_DEPTH) return;
    for (child = fz_xml_down(node); child; child = fz_xml_next(child)) {
        if (pa->d->in_math && write_math(ctx, pa, child, depth + 1)) continue;
        if (fz_xml_is_tag(child, "oMath")) {
            pa->d->in_math++;
            write_inline(ctx, pa, child, depth + 1);
            pa->d->in_math--;
        }
        // also m:r, a run of an equation
        else if (fz_xml_is_tag(child, "r"))
            write_run(ctx, pa, child, depth + 1);
        else if (fz_xml_is_tag(child, "hyperlink") || fz_xml_is_tag(child, "fldSimple"))
            write_link(ctx, pa, child, depth + 1);
        else if (fz_xml_is_tag(child, "bookmarkStart"))
            add_bookmark(ctx, pa->d, child, pa);
        else if (fz_xml_is_tag(child, "AlternateContent")) {
            fz_xml* branch = alternate_branch(child);
            if (branch) write_inline(ctx, pa, branch, depth + 1);
        }
        // deleted and moved away text, properties, phonetic guides
        else if (!fz_xml_is_tag(child, "del") && !fz_xml_is_tag(child, "moveFrom") && !fz_xml_is_tag(child, "pPr") &&
                 !fz_xml_is_tag(child, "rPr") && !fz_xml_is_tag(child, "rt") && !fz_xml_is_tag(child, "sdtPr") &&
                 !fz_xml_is_tag(child, "sdtEndPr"))
            write_inline(ctx, pa, child, depth + 1);
    }
}

static const char* style_id_of(fz_context* ctx, docx* d, fz_xml* p) {
    const char* id = child_val(ctx, fz_xml_find_down(p, "pPr"), "pStyle");
    return id ? id : d->def_para ? d->def_para->id : "";
}

// numbering from the paragraph or its style; the level's indents go under the
// paragraph's own, and over the style's unless the style did the numbering
static void apply_numbering(fz_context* ctx, paragraph* pa, fz_xml* ppr) {
    docx* d = pa->d;
    para_props direct, lvl;
    int num_id, ilvl, own;
    num_def* num;

    init_para_props(&direct);
    apply_para_props(ctx, &direct, ppr);
    own = direct.num_id != UNSET;
    num_id = own ? direct.num_id : pa->p.num_id;
    ilvl = direct.ilvl != UNSET ? direct.ilvl : pa->p.ilvl;
    if (num_id <= 0) return;
    num = find_by_id(d->nums, d->num_nums, sizeof(num_def), num_id);
    if (!num) return;
    // a style may name its level in the numbering instead
    if (ilvl == UNSET) {
        style* s = pa->style;
        int depth, l;
        for (depth = 0; s && depth < MAX_STYLE_CHAIN && ilvl == UNSET; depth++) {
            for (l = 0; l < NUM_LEVELS && ilvl == UNSET; l++) {
                const char* id = child_val(ctx, num_level(num, l), "pStyle");
                if (id && !strcmp(id, s->id)) ilvl = l;
            }
            s = find_style(d, child_val(ctx, s->node, "basedOn"));
        }
        if (ilvl == UNSET) ilvl = 0;
    }
    if (!num_level(num, ilvl)) return;
    pa->num = num;
    pa->ilvl = ilvl;

    init_para_props(&lvl);
    apply_para_props(ctx, &lvl, fz_xml_find_down(num_level(num, ilvl), "pPr"));
#define INDENT(field) \
    if (lvl.field != NO_VALUE && (own || pa->p.field == NO_VALUE)) pa->p.field = lvl.field;
    INDENT(left);
    INDENT(right);
    INDENT(first_line);
    INDENT(left_chars);
    INDENT(right_chars);
    INDENT(first_chars);
#undef INDENT
}

// a sectPr that ends a section, not one kept by change tracking
static int is_section(fz_xml* node) {
    fz_xml* up = fz_xml_up(node);
    return fz_xml_is_tag(up, "body") || (fz_xml_is_tag(up, "pPr") && fz_xml_is_tag(fz_xml_up(up), "p"));
}

static fz_xml* next_section(fz_xml* sect) {
    do sect = fz_xml_find_next_dfs(sect, "sectPr", NULL, NULL);
    while (sect && !is_section(sect));
    return sect;
}

// of the section's document grid, 12pt without one
static float line_pitch(fz_context* ctx, fz_xml* sect) {
    float pitch = twips(att(ctx, fz_xml_find_down(sect, "docGrid"), "linePitch"));
    return pitch > 0 ? fz_min(pitch, 1584) : 12;
}

static float space(const docx* d, float points, float lines) {
    if (lines != NO_VALUE) return bounded(lines * d->line_pitch, 0, 1584);
    return points == NO_VALUE ? 0 : points;
}

// siblings that are elements: indented XML has white space between them
static fz_xml* next_element(fz_xml* node) {
    do node = fz_xml_next(node);
    while (node && !fz_xml_tag(node));
    return node;
}

static fz_xml* prev_element(fz_xml* node) {
    do node = fz_xml_prev(node);
    while (node && !fz_xml_tag(node));
    return node;
}

// does the section after the one sect ends begin on a new page
static int next_section_breaks(fz_context* ctx, fz_xml* sect) {
    const char* type;
    sect = next_section(sect);
    if (!sect) return 0;
    type = child_val(ctx, sect, "type");
    return !type || (strcmp(type, "continuous") && strcmp(type, "nextColumn"));
}

static void write_paragraph(fz_context* ctx, docx* d, fz_xml* node, int depth) {
    paragraph* pa;
    fz_xml* ppr = fz_xml_find_down(node, "pPr");
    fz_xml *prev, *next;
    const char* id = style_id_of(ctx, d, node);
    int i, section_break;
    fz_xml* sect = fz_xml_find_down(ppr, "sectPr");

    pa = d->paras[d->para_depth];
    if (!pa) pa = d->paras[d->para_depth] = fz_pool_alloc(ctx, d->pool, sizeof *pa);
    d->para_depth++;
    memset(pa, 0, sizeof *pa);
    pa->d = d;
    pa->style = find_style(d, child_val(ctx, ppr, "pStyle"));
    if (!pa->style) pa->style = d->def_para;

    pa->p = d->defaults_p;
    pa->base = d->defaults_r;
    if (pa->style) {
        resolve_style(ctx, d, pa->style);
        pa->p = pa->style->p;
        overlay_run_props(&pa->base, &pa->style->r, 0);
        pa->level = pa->style->level;
    }
    if (d->num_layers) {
        // the table style goes between the defaults and the paragraph style
        pa->p = d->defaults_p;
        pa->base = d->defaults_r;
        for (i = 0; i < d->num_layers; i++) {
            apply_para_props(ctx, &pa->p, fz_xml_find_down(d->layers[i], "pPr"));
            apply_run_props(ctx, d, &pa->base, fz_xml_find_down(d->layers[i], "rPr"));
        }
        if (pa->style) {
            style* chain[MAX_STYLE_CHAIN];
            int n = style_chain(ctx, d, pa->style, chain);
            while (n--) apply_para_props(ctx, &pa->p, fz_xml_find_down(chain[n]->node, "pPr"));
            overlay_run_props(&pa->base, &pa->style->r, 0);
        }
    }
    apply_numbering(ctx, pa, ppr);
    apply_para_props(ctx, &pa->p, ppr);
    {
        const char* outline = child_val(ctx, ppr, "outlineLvl");
        if (outline) {
            int level = (int)number(outline, 0, 9) + 1;
            pa->level = level > 9 ? 0 : fz_mini(level, 6);
        }
    }

    if (pa->base.size == 0) pa->base.size = d->body.size;
    if (!pa->base.font) pa->base.font = d->body.font;
    // runs inherit these from the paragraph's element, not from here
    pa->base.vert = VERT_BASE;
    pa->base.caps = 0;

    pa->mark = pa->base;
    apply_run_props(ctx, d, &pa->mark, fz_xml_find_down(ppr, "rPr"));

    pa->space_before = pa->p.before_auto == 1 ? 14 : space(d, pa->p.before, pa->p.before_lines);
    pa->space_after = pa->p.after_auto == 1 ? 14 : space(d, pa->p.after, pa->p.after_lines);
    if (pa->p.contextual == 1) {
        prev = prev_element(node);
        next = next_element(node);
        if (fz_xml_is_tag(prev, "p") && !strcmp(style_id_of(ctx, d, prev), id)) pa->space_before = 0;
        if (fz_xml_is_tag(next, "p") && !strcmp(style_id_of(ctx, d, next), id)) pa->space_after = 0;
    }

    write_inline(ctx, pa, node, depth + 1);
    // an instruction doesn't go on in the next paragraph; without this a field
    // that is never separated would hide the rest of the document
    for (i = 0; i < fz_mini(d->field_depth, MAX_FIELDS); i++) d->fields[i].separated = 1;
    d->unseparated = 0;

    section_break = sect && !d->table_depth && !d->note_number && next_section_breaks(ctx, sect);

    // an empty paragraph is an empty line, but not one that only ends a page
    if (!pa->opened && !pa->broke && pa->mark.vanish != 1 && !(section_break && d->has_content)) {
        pa->base.size = pa->mark.size;
        pa->level = 0; // no blank outline entry
        open_paragraph(ctx, pa);
        fz_write_string(ctx, d->out, "&#160;");
    }
    close_paragraph(ctx, pa);

    for (i = 0; i < pa->num_boxes; i++) {
        d->prev_after = 0;
        write_blocks(ctx, d, pa->boxes[i], depth + 1);
    }
    if (section_break) d->page_break = 1;
    if (sect && !d->table_depth && !d->note_number) d->line_pitch = line_pitch(ctx, next_section(sect));
    d->para_depth--;
}

// paragraphs and the elements that hold them: tables, content controls,
// inserted text, ...
static void write_blocks(fz_context* ctx, docx* d, fz_xml* node, int depth) {
    fz_xml* child;

    if (depth > MAX_DEPTH) return;
    for (child = fz_xml_down(node); child; child = fz_xml_next(child)) {
        // the paragraph every cell ends with adds no line after a nested table
        if (fz_xml_is_tag(node, "tc") && fz_xml_is_tag(child, "p") && !next_element(child) &&
            fz_xml_is_tag(prev_element(child), "tbl") && !has_text(child, 0) && !d->num_pending)
            continue;
        if (fz_xml_is_tag(child, "p"))
            write_paragraph(ctx, d, child, depth + 1);
        else if (fz_xml_is_tag(child, "bookmarkStart"))
            add_bookmark(ctx, d, child, NULL);
        else if (fz_xml_is_tag(child, "tbl")) {
            d->prev_after = 0;
            write_table(ctx, d, child, depth + 1);
            d->prev_after = 0;
        } else if (fz_xml_is_tag(child, "AlternateContent")) {
            fz_xml* branch = alternate_branch(child);
            if (branch) write_blocks(ctx, d, branch, depth + 1);
        } else if (fz_xml_is_tag(child, "tr") && fz_xml_find_down(fz_xml_find_down(child, "trPr"), "del"))
            continue;
        else if (!fz_xml_is_tag(child, "del") && !fz_xml_is_tag(child, "moveFrom") && !fz_xml_is_tag(child, "sectPr") &&
                 !fz_xml_is_tag(child, "sdtPr") && !fz_xml_is_tag(child, "sdtEndPr") &&
                 !fz_xml_is_tag(child, "tblPr") && !fz_xml_is_tag(child, "trPr") && !fz_xml_is_tag(child, "tcPr"))
            write_blocks(ctx, d, child, depth + 1);
    }
}

/* tables */

typedef struct {
    fz_xml *tc, *last; // the cell and the last one merged into it
    int row, col, span, rowspan;
    int next;   // cell whose content goes after this one's, -1
    int tail;   // last one of that chain, or near it
    int merged; // part of another cell
    border edges[4];
    signed char level[4];
} tcell;

typedef struct {
    fz_xml* tr;
    int first, n;  // cells
    int marks_end; // bookmarks up to the row's end
    int before, after;
    float height; // the minimum the converter asks for, 0 = none
} trow;

enum {
    COND_WHOLE,
    COND_ROW,
    COND_COL,
    COND_CORNER
};

typedef struct {
    trow* rows;
    int num_rows, max_rows;
    tcell* cells;
    int num_cells, max_cells;
    int ncol, nested, too_big;
    fz_xml** marks; // bookmarks, in document order
    int num_marks, max_marks, marks_written;
    fz_xml* stray[16]; // content outside any cell
    int num_stray;

    fz_xml* tbl_pr;
    style* chain[MAX_STYLE_CHAIN];
    int num_chain;
    int look; // bits of w:tblLook
    int row_band, col_band;
} table;

#define LOOK_FIRST_ROW 0x20
#define LOOK_LAST_ROW 0x40
#define LOOK_FIRST_COL 0x80
#define LOOK_LAST_COL 0x100
#define LOOK_NO_HBAND 0x200
#define LOOK_NO_VBAND 0x400

static int bounded_int(const char* s, int lo, int hi) {
    int n = s ? fz_atoi(s) : lo;
    return fz_clampi(n, lo, hi);
}

static void add_row(fz_context* ctx, table* t, fz_xml* tr) {
    fz_xml* trpr = fz_xml_find_down(tr, "trPr");
    trow* row;
    if (fz_xml_find_down(trpr, "del")) return; // deleted with tracking
    if (t->num_rows == t->max_rows) {
        int max = t->max_rows ? t->max_rows * 2 : 16;
        t->rows = fz_realloc_array(ctx, t->rows, max, trow);
        t->max_rows = max;
    }
    row = &t->rows[t->num_rows++];
    memset(row, 0, sizeof *row);
    row->tr = tr;
    row->first = t->num_cells;
    row->before = bounded_int(child_val(ctx, trpr, "gridBefore"), 0, MAX_COLS);
    row->after = bounded_int(child_val(ctx, trpr, "gridAfter"), 0, MAX_COLS);
}

static void add_cell(fz_context* ctx, table* t, fz_xml* tc) {
    fz_xml* pr = fz_xml_find_down(tc, "tcPr");
    tcell* cell;
    if (t->num_cells == t->max_cells) {
        int max = t->max_cells ? t->max_cells * 2 : 64;
        t->cells = fz_realloc_array(ctx, t->cells, max, tcell);
        t->max_cells = max;
    }
    cell = &t->cells[t->num_cells++];
    memset(cell, 0, sizeof *cell);
    cell->tc = cell->last = tc;
    cell->row = t->num_rows - 1;
    cell->span = bounded_int(child_val(ctx, pr, "gridSpan"), 1, MAX_COLS);
    cell->rowspan = 1;
    cell->next = -1;
    cell->tail = t->num_cells - 1;
    if (fz_xml_find_down(tc, "tbl")) t->nested = 1;
    t->rows[t->num_rows - 1].n++;
}

// a bookmark something links to
static void add_mark(fz_context* ctx, docx* d, table* t, fz_xml* node) {
    if (target_index(d, att(ctx, node, "name")) < 0 || t->num_marks >= MAX_BOOKMARK_LINKS) return;
    if (t->num_marks == t->max_marks) {
        int max = t->max_marks ? t->max_marks * 2 : 8;
        t->marks = fz_realloc_array(ctx, t->marks, max, fz_xml*);
        t->max_marks = max;
    }
    t->marks[t->num_marks++] = node;
}

static void write_marks(fz_context* ctx, docx* d, table* t, int end) {
    while (t->marks_written < end) add_bookmark(ctx, d, t->marks[t->marks_written++], NULL);
}

// the rows of a table, or the cells of its last row
static void collect_table(fz_context* ctx, docx* d, table* t, fz_xml* node, int in_row, int depth) {
    fz_xml* child;
    if (depth > MAX_DEPTH) return;
    for (child = fz_xml_down(node); child; child = fz_xml_next(child)) {
        if (t->num_rows > MAX_GRID_CELLS / 4 || t->num_cells > MAX_GRID_CELLS) {
            t->too_big = 1;
            return;
        }
        if (!in_row && fz_xml_is_tag(child, "tr")) {
            add_row(ctx, t, child);
            if (t->num_rows && t->rows[t->num_rows - 1].tr == child) {
                collect_table(ctx, d, t, child, 1, depth + 1);
                t->rows[t->num_rows - 1].marks_end = t->num_marks;
            }
        } else if (in_row && fz_xml_is_tag(child, "tc"))
            add_cell(ctx, t, child);
        else if (fz_xml_is_tag(child, "bookmarkStart"))
            add_mark(ctx, d, t, child);
        else if (fz_xml_is_tag(child, "p") || fz_xml_is_tag(child, "tbl")) {
            if (t->num_stray < (int)nelem(t->stray)) t->stray[t->num_stray++] = child;
        } else if (fz_xml_is_tag(child, "AlternateContent")) {
            fz_xml* branch = alternate_branch(child);
            if (branch) collect_table(ctx, d, t, branch, in_row, depth + 1);
        } else if (!fz_xml_is_tag(child, "del") && !fz_xml_is_tag(child, "moveFrom") &&
                   !fz_xml_is_tag(child, "tblPr") && !fz_xml_is_tag(child, "trPr") && !fz_xml_is_tag(child, "tcPr") &&
                   !fz_xml_is_tag(child, "tblPrEx") && !fz_xml_is_tag(child, "tblGrid") &&
                   !fz_xml_is_tag(child, "sdtPr") && !fz_xml_is_tag(child, "sdtEndPr"))
            collect_table(ctx, d, t, child, in_row, depth + 1);
    }
}

// "restart", "continue" or NULL
static const char* merge_kind(fz_context* ctx, fz_xml* tc, const char* tag) {
    fz_xml* node = fz_xml_find_down(fz_xml_find_down(tc, "tcPr"), tag);
    const char* v;
    if (!node) return NULL;
    v = att(ctx, node, "val");
    return v && !strcmp(v, "restart") ? "restart" : "continue";
}

static void append_content(table* t, int origin, int from) {
    int to = t->cells[origin].tail;
    while (t->cells[to].next >= 0) to = t->cells[to].next;
    t->cells[to].next = from;
    t->cells[origin].tail = from;
}

// puts the cells on the grid and merges them
static void place_cells(fz_context* ctx, table* t) {
    int open[MAX_COLS]; // the cell a vertical merge in this column continues
    int r, i, k;

    for (i = 0; i < MAX_COLS; i++) open[i] = -1;
    for (r = 0; r < t->num_rows; r++) {
        trow* row = &t->rows[r];
        int col = row->before;
        int end = row->first + row->n;
        for (k = row->first; k < end; k++) {
            tcell* cell = &t->cells[k];
            const char* v = merge_kind(ctx, cell->tc, "vMerge");
            const char* h = merge_kind(ctx, cell->tc, "hMerge");
            int span = cell->span, origin = -1, last = k;

            // the cells merged to the right count for the merge with the one above
            if (h && !strcmp(h, "restart")) {
                while (last + 1 < end) {
                    h = merge_kind(ctx, t->cells[last + 1].tc, "hMerge");
                    if (!h || strcmp(h, "continue")) break;
                    span += t->cells[++last].span;
                }
            }
            if (col + span > MAX_COLS) {
                t->too_big = 1;
                return;
            }
            cell->col = col;
            cell->span = span;
            cell->last = t->cells[last].tc;
            for (i = k + 1; i <= last; i++) {
                append_content(t, k, i);
                t->cells[i].merged = 1;
            }
            k = last;
            if (v && !strcmp(v, "continue") && open[col] >= 0) {
                tcell* o = &t->cells[open[col]];
                // the same column, in the next row, and no narrower
                if (o->col == col && o->row + o->rowspan == r && span >= o->span) origin = open[col];
            }
            for (i = col; i < col + span; i++) open[i] = -1;
            if (origin >= 0) {
                tcell* o = &t->cells[origin];
                o->rowspan++;
                o->last = cell->last;
                append_content(t, origin, (int)(cell - t->cells));
                cell->merged = 1;
                // columns past the origin's are filled like any other gap
                open[col] = origin;
            } else if (v)
                open[col] = (int)(cell - t->cells);
            col += span;
        }
        col += row->after;
        if (col > MAX_COLS) {
            t->too_big = 1;
            return;
        }
        t->ncol = fz_maxi(t->ncol, col);
    }
}

// rows where no cell starts have no height in the layout: take them out
static void drop_empty_rows(fz_context* ctx, table* t) {
    int* dropped; // dropped[r]: empty rows above row r
    int r, k, n = 0;
    if (!t->num_rows) return;
    dropped = fz_malloc_array(ctx, t->num_rows + 1, int);
    dropped[0] = 0;
    for (r = 0; r < t->num_rows; r++) {
        trow* row = &t->rows[r];
        int origins = 0;
        for (k = row->first; k < row->first + row->n; k++) origins += !t->cells[k].merged;
        dropped[r + 1] = dropped[r] + !origins;
    }
    for (k = 0; k < t->num_cells; k++) {
        tcell* c = &t->cells[k];
        if (!c->merged) c->rowspan -= dropped[fz_mini(c->row + c->rowspan, t->num_rows)] - dropped[c->row];
        c->row -= dropped[c->row];
    }
    for (r = 0; r < t->num_rows; r++)
        if (dropped[r + 1] == dropped[r]) t->rows[n++] = t->rows[r];
    t->num_rows = n;
    fz_free(ctx, dropped);
}

// a width of w:tblW or w:tcW in points, 0 if it doesn't say
static float width_value(fz_context* ctx, fz_xml* node, float base) {
    const char* w = att(ctx, node, "w");
    const char* type = att(ctx, node, "type");
    if (!w) return 0;
    if (strchr(w, '%')) return base * number(w, 0, 100) / 100;
    if (type && !strcmp(type, "pct")) return base * number(w, 0, 5000) / 5000;
    if (type && (!strcmp(type, "auto") || !strcmp(type, "nil"))) return 0;
    return fz_max(twips(w), 0);
}

// the widths of the grid columns; returns 0 to let the layout size them
static int column_widths(fz_context* ctx, docx* d, fz_xml* tbl, table* t, float* widths, float indent_by) {
    float avail = d->table_depth > 1 ? d->cell_width : d->text_width;
    int need = t->nested || d->table_depth > 1;
    float total, known = 0, sum = 0;
    fz_xml* node;
    int i, k, unknown = 0;

    if (avail <= 0) {
        if (!need) return 0;
        avail = DEFAULT_TEXT_WIDTH;
    }
    for (i = 0; i < t->ncol; i++) widths[i] = 0;
    node = fz_xml_find_down(fz_xml_find_down(tbl, "tblGrid"), "gridCol");
    for (i = 0; node && i < t->ncol; node = fz_xml_find_next(node, "gridCol"), i++)
        widths[i] = fz_max(twips(att(ctx, node, "w")), 0);
    for (k = 0; k < t->num_cells; k++) {
        tcell* c = &t->cells[k];
        if (c->merged || c->span != 1 || widths[c->col] > 0) continue;
        widths[c->col] = width_value(ctx, fz_xml_find_down(fz_xml_find_down(c->tc, "tcPr"), "tcW"), avail);
    }
    total = width_value(ctx, fz_xml_find_down(t->tbl_pr, "tblW"), avail);
    for (i = 0; i < t->ncol; i++) {
        if (widths[i] > 0)
            known += widths[i];
        else
            unknown++;
    }
    if (unknown) {
        float share;
        if (!known && !total && !need) return 0;
        share = ((total ? total : avail) - known) / unknown;
        if (share < 18) share = 18;
        for (i = 0; i < t->ncol; i++)
            if (widths[i] <= 0) widths[i] = share;
    }
    for (i = 0; i < t->ncol; i++) sum += widths[i];
    // the preferred width of the table wins over a grid that disagrees
    if (total > 0 && fz_abs(sum - total) > total * 0.02f) {
        for (i = 0; i < t->ncol; i++) widths[i] *= total / sum;
        sum = total;
    }
    // too wide for the page: fit it
    avail = fz_max(avail - fz_max(indent_by, 0), avail / 2);
    if (sum > avail)
        for (i = 0; i < t->ncol; i++) widths[i] *= avail / sum;
    return 1;
}

static void add_layer(docx* d, int* kinds, fz_xml* node, int kind) {
    if (!node || d->num_layers >= MAX_LAYERS) return;
    kinds[d->num_layers] = kind;
    d->layers[d->num_layers++] = node;
}

static void add_condition(fz_context* ctx, docx* d, table* t, int* kinds, const char* type, int kind) {
    int i;
    for (i = t->num_chain - 1; i >= 0; i--) {
        fz_xml* node = fz_xml_find_down(t->chain[i]->node, "tblStylePr");
        for (; node; node = fz_xml_find_next(node, "tblStylePr")) {
            const char* v = att(ctx, node, "type");
            if (v && !strcmp(v, type)) add_layer(d, kinds, node, kind);
        }
    }
}

// the parts of the table style that apply to a cell, weakest first
static void cell_layers(fz_context* ctx, docx* d, table* t, const tcell* c, int* kinds) {
    int look = t->look, i;
    int first_row = (look & LOOK_FIRST_ROW) && c->row == 0;
    int last_row = (look & LOOK_LAST_ROW) && c->row + c->rowspan == t->num_rows;
    int first_col = (look & LOOK_FIRST_COL) && c->col == 0;
    int last_col = (look & LOOK_LAST_COL) && c->col + c->span == t->ncol;

    d->num_layers = 0;
    for (i = t->num_chain - 1; i >= 0; i--) add_layer(d, kinds, t->chain[i]->node, COND_WHOLE);
    if (!(look & LOOK_NO_VBAND) && !first_col && !last_col) {
        int n = (c->col - ((look & LOOK_FIRST_COL) ? 1 : 0)) / t->col_band;
        add_condition(ctx, d, t, kinds, n % 2 ? "band2Vert" : "band1Vert", COND_COL);
    }
    if (!(look & LOOK_NO_HBAND) && !first_row && !last_row) {
        int n = (c->row - ((look & LOOK_FIRST_ROW) ? 1 : 0)) / t->row_band;
        add_condition(ctx, d, t, kinds, n % 2 ? "band2Horz" : "band1Horz", COND_ROW);
    }
    if (first_row) add_condition(ctx, d, t, kinds, "firstRow", COND_ROW);
    if (last_row) add_condition(ctx, d, t, kinds, "lastRow", COND_ROW);
    if (first_col) add_condition(ctx, d, t, kinds, "firstCol", COND_COL);
    if (last_col) add_condition(ctx, d, t, kinds, "lastCol", COND_COL);
    if (first_row && first_col) add_condition(ctx, d, t, kinds, "nwCell", COND_CORNER);
    if (first_row && last_col) add_condition(ctx, d, t, kinds, "neCell", COND_CORNER);
    if (last_row && first_col) add_condition(ctx, d, t, kinds, "swCell", COND_CORNER);
    if (last_row && last_col) add_condition(ctx, d, t, kinds, "seCell", COND_CORNER);
}

static const char* side_names[4] = {"top", "right", "bottom", "left"};

static fz_xml* side_node(fz_xml* parent, int side) {
    fz_xml* node = fz_xml_find_down(parent, side_names[side]);
    if (!node && side == SIDE_L) node = fz_xml_find_down(parent, "start");
    if (!node && side == SIDE_R) node = fz_xml_find_down(parent, "end");
    return node;
}

static void set_edge(fz_context* ctx, tcell* c, int side, fz_xml* node, int level) {
    if (!node) return;
    apply_border(ctx, &c->edges[side], node);
    c->level[side] = level;
}

// one level of borders for a cell. outer: the sides on the edge of what the
// borders are for
static void apply_edges(fz_context* ctx, tcell* c, fz_xml* borders, const int* outer, int level) {
    int s;
    if (!borders) return;
    for (s = 0; s < 4; s++) {
        fz_xml* node = outer[s] ? side_node(borders, s)
                                : fz_xml_find_down(borders, s == SIDE_T || s == SIDE_B ? "insideH" : "insideV");
        set_edge(ctx, c, s, node, level);
    }
}

typedef struct {
    float margin[4];
    int shading, valign;
} cell_format;

static void apply_margins(fz_context* ctx, float* margin, fz_xml* mar) {
    int s;
    if (!mar) return;
    for (s = 0; s < 4; s++) {
        fz_xml* node = side_node(mar, s);
        const char* type = att(ctx, node, "type");
        const char* w = att(ctx, node, "w");
        if (w && (!type || !strcmp(type, "dxa") || !strcmp(type, "nil"))) margin[s] = fz_clamp(twips(w), 0, 144);
    }
}

static void apply_cell_pr(fz_context* ctx, cell_format* f, fz_xml* tcpr) {
    const char* v;
    int color;
    if (!tcpr) return;
    color = shading_color(ctx, fz_xml_find_down(tcpr, "shd"));
    if (color != COLOR_UNSET) f->shading = color;
    v = child_val(ctx, tcpr, "vAlign");
    if (v) f->valign = !strcmp(v, "center") ? 1 : !strcmp(v, "bottom") ? 2 : 0;
}

// borders, margins and shading of a cell: table style, table, row, cell
static void format_cell(fz_context* ctx, docx* d, table* t, tcell* c, const int* kinds, const int* outer,
                        cell_format* f) {
    fz_xml* ex = fz_xml_find_down(t->rows[c->row].tr, "tblPrEx");
    fz_xml* tcpr = fz_xml_find_down(c->tc, "tcPr");
    fz_xml* last_borders = fz_xml_find_down(fz_xml_find_down(c->last, "tcPr"), "tcBorders");
    int i;

    f->margin[SIDE_T] = f->margin[SIDE_B] = 0;
    f->margin[SIDE_L] = f->margin[SIDE_R] = CELL_MARGIN;
    f->shading = COLOR_UNSET;
    f->valign = 0;

    for (i = 0; i < d->num_layers; i++) {
        fz_xml* layer = d->layers[i];
        fz_xml* pr = fz_xml_find_down(layer, "tcPr");
        fz_xml* borders = fz_xml_find_down(pr, "tcBorders");
        int region[4];
        memcpy(region, outer, sizeof region);
        if (kinds[i] == COND_WHOLE) {
            fz_xml* tblpr = fz_xml_find_down(layer, "tblPr");
            int color = shading_color(ctx, fz_xml_find_down(tblpr, "shd"));
            if (color != COLOR_UNSET) f->shading = color;
            apply_margins(ctx, f->margin, fz_xml_find_down(tblpr, "tblCellMar"));
            apply_edges(ctx, c, fz_xml_find_down(tblpr, "tblBorders"), outer, 1);
        } else if (kinds[i] == COND_ROW) {
            region[SIDE_T] = region[SIDE_B] = 1;
        } else if (kinds[i] == COND_COL) {
            region[SIDE_L] = region[SIDE_R] = 1;
            region[SIDE_T] = c->row == 0;
            region[SIDE_B] = c->row + c->rowspan == t->num_rows;
        } else {
            region[0] = region[1] = region[2] = region[3] = 1;
        }
        apply_edges(ctx, c, borders, region, kinds[i] == COND_WHOLE ? 1 : 2);
        apply_margins(ctx, f->margin, fz_xml_find_down(pr, "tcMar"));
        apply_cell_pr(ctx, f, pr);
    }
    {
        int color = shading_color(ctx, fz_xml_find_down(t->tbl_pr, "shd"));
        if (color != COLOR_UNSET) f->shading = color;
    }
    apply_margins(ctx, f->margin, fz_xml_find_down(t->tbl_pr, "tblCellMar"));
    apply_margins(ctx, f->margin, fz_xml_find_down(ex, "tblCellMar"));
    apply_edges(ctx, c, fz_xml_find_down(t->tbl_pr, "tblBorders"), outer, 1);
    apply_edges(ctx, c, fz_xml_find_down(ex, "tblBorders"), outer, 1);
    // the cell's own; of a merged cell, the far sides are the last one's
    set_edge(ctx, c, SIDE_T, side_node(fz_xml_find_down(tcpr, "tcBorders"), SIDE_T), 3);
    set_edge(ctx, c, SIDE_L, side_node(fz_xml_find_down(tcpr, "tcBorders"), SIDE_L), 3);
    set_edge(ctx, c, SIDE_B, side_node(last_borders, SIDE_B), 3);
    set_edge(ctx, c, SIDE_R, side_node(last_borders, SIDE_R), 3);
    apply_margins(ctx, f->margin, fz_xml_find_down(tcpr, "tcMar"));
    apply_cell_pr(ctx, f, tcpr);
}

// the stronger of two borders on the same line
static void stronger_edge(border* b, int* level, const border* other, int other_level) {
    float a = b->css ? b->width : 0;
    float o = other->css ? other->width : 0;
    if (other_level > *level || (other_level == *level && o > a)) {
        *b = *other;
        *level = other_level;
    }
}

// the border a cell draws on a side: every line is drawn by one cell, the one
// below or to the right of it
static border edge_to_draw(const table* t, const int* map, const tcell* c, int side) {
    border none = {0};
    border b = c->edges[side];
    int level = c->level[side];
    int horizontal = side == SIDE_T || side == SIDE_B;
    int n = horizontal ? c->span : c->rowspan;
    int i, open = 0;

    for (i = 0; i < n; i++) {
        int r = c->row + (horizontal ? (side == SIDE_T ? -1 : c->rowspan) : i);
        int col = c->col + (horizontal ? i : (side == SIDE_L ? -1 : c->span));
        int k = r < 0 || r >= t->num_rows || col < 0 || col >= t->ncol ? -1 : map[r * t->ncol + col];
        if (k < 0) {
            open = 1;
            continue;
        }
        if (side == SIDE_T || side == SIDE_L)
            stronger_edge(&b, &level, &t->cells[k].edges[(side + 2) % 4], t->cells[k].level[(side + 2) % 4]);
    }
    if ((side == SIDE_B || side == SIDE_R) && !open) return none;
    return b;
}

// the cells of the table to the grid and their borders
static void format_cells(fz_context* ctx, docx* d, table* t, int* map, cell_format* formats) {
    int kinds[MAX_LAYERS];
    int r, col, k;

    for (k = 0; k < t->num_rows * t->ncol; k++) map[k] = -1;
    for (k = 0; k < t->num_cells; k++) {
        tcell* c = &t->cells[k];
        if (c->merged || c->row >= t->num_rows) continue;
        for (r = c->row; r < c->row + c->rowspan && r < t->num_rows; r++)
            for (col = c->col; col < c->col + c->span; col++) map[r * t->ncol + col] = k;
    }
    for (k = 0; k < t->num_cells; k++) {
        tcell* c = &t->cells[k];
        int outer[4], s, i;
        if (c->merged) continue;
        for (s = 0; s < 4; s++) {
            int horizontal = s == SIDE_T || s == SIDE_B;
            int n = horizontal ? c->span : c->rowspan;
            outer[s] = 1;
            for (i = 0; i < n; i++) {
                r = c->row + (horizontal ? (s == SIDE_T ? -1 : c->rowspan) : i);
                col = c->col + (horizontal ? i : (s == SIDE_L ? -1 : c->span));
                if (r >= 0 && r < t->num_rows && col >= 0 && col < t->ncol && map[r * t->ncol + col] >= 0) outer[s] = 0;
            }
        }
        cell_layers(ctx, d, t, c, kinds);
        format_cell(ctx, d, t, c, kinds, outer, &formats[k]);
    }
}

// the width of the line after putting a word on it, or on the next one
static float add_word(float line, float word, float width, int* lines) {
    if (word <= 0 || line + word <= width + 0.01f) return line + word;
    if (line > 0) (*lines)++;
    for (; word > width && *lines < 1000; word -= width) (*lines)++;
    return word;
}

// about how tall the paragraphs of a cell are at this width
static float estimate_height(fz_context* ctx, docx* d, fz_xml* node, float width, int depth) {
    fz_xml* child;
    float h = 0;

    if (depth > 8) return 0;
    for (child = fz_xml_down(node); child; child = fz_xml_next(child)) {
        fz_xml* run;
        fz_font* font;
        float size = d->body.size, line = 0, word = 0;
        const char* v;
        int lines = 1;

        if (!fz_xml_is_tag(child, "p")) {
            if (!fz_xml_is_tag(child, "tcPr") && !fz_xml_is_tag(child, "tbl"))
                h += estimate_height(ctx, d, child, width, depth + 1);
            continue;
        }
        v = child_val(ctx, fz_xml_find_down(fz_xml_find_down(child, "r"), "rPr"), "sz");
        if (v && measure(v, 0.5f) >= 1) size = fz_min(measure(v, 0.5f), 1638);
        font = load_measure_font(ctx, d, d->body.font, 0, 0);
        for (run = fz_xml_find_down(child, "r"); run; run = fz_xml_find_next(run, "r")) {
            fz_xml* part;
            for (part = fz_xml_down(run); part; part = fz_xml_next(part)) {
                const char* s = fz_xml_is_tag(part, "t") ? fz_xml_text(fz_xml_down(part)) : NULL;
                int ch;
                if (fz_xml_is_tag(part, "drawing")) {
                    fz_xml* inner = fz_xml_down(part);
                    if (inner && !fz_xml_tag(inner)) inner = next_element(inner);
                    fz_xml* extent = fz_xml_find_down(inner, "extent");
                    float w = emu(extent, "cx") / EMU_PER_PT, ph = emu(extent, "cy") / EMU_PER_PT;
                    if (w > 0) h += bounded(ph * fz_min(1, width / w), 0, 3168);
                }
                if (fz_xml_is_tag(part, "br")) {
                    lines++;
                    line = word = 0;
                }
                while (s && *s && lines < 1000) {
                    s += fz_chartorune(&ch, s);
                    if (ch == ' ') {
                        line = add_word(line, word, width, &lines);
                        line += size * char_width(ctx, font, ch);
                        word = 0;
                        continue;
                    }
                    // East Asian text breaks anywhere
                    if (is_east_asian(ch)) {
                        line = add_word(line, word, width, &lines);
                        line = add_word(line, size, width, &lines);
                        word = 0;
                    } else
                        word += size * char_width(ctx, font, ch);
                }
            }
        }
        add_word(line, word, width, &lines);
        h += lines * size * SINGLE_LINE;
    }
    return h;
}

// of a cell and what was merged into it, as write_cell_content writes it
static float content_height(fz_context* ctx, docx* d, table* t, int k, float width) {
    float h = 0;
    int i;
    for (i = k; i >= 0; i = t->cells[i].next)
        if (i == k || has_text(t->cells[i].tc, 0)) h += estimate_height(ctx, d, t->cells[i].tc, width, 0);
    return h;
}

// The layout puts the last row of a vertical merge below a merged cell that is
// taller than the rows above it, leaving a hole. Make those rows taller.
static void fit_merged_cells(fz_context* ctx, docx* d, table* t, const cell_format* formats, const float* widths) {
    float* rows;
    int k, i, r, merged = 0;

    for (k = 0; k < t->num_cells; k++) merged |= t->cells[k].rowspan > 1;
    if (!merged) return;
    rows = fz_malloc_array(ctx, t->num_rows, float);
    fz_try(ctx) {
        for (r = 0; r < t->num_rows; r++) {
            fz_xml* height = fz_xml_find_down(fz_xml_find_down(t->rows[r].tr, "trPr"), "trHeight");
            rows[r] = fz_min(twips(att(ctx, height, "val")), 1584);
        }
        // the rows as their own cells make them, then what merged cells need
        for (merged = 0; merged < 2; merged++) {
            for (k = 0; k < t->num_cells; k++) {
                tcell* c = &t->cells[k];
                float width = 0, h = 0, have = 0;
                if (c->merged || (c->rowspan > 1) != merged) continue;
                for (i = 0; i < c->span; i++) width += widths ? widths[c->col + i] : DEFAULT_TEXT_WIDTH / t->ncol;
                width = fz_max(width - formats[k].margin[SIDE_L] - formats[k].margin[SIDE_R], 10);
                h = content_height(ctx, d, t, k, width);
                h += formats[k].margin[SIDE_T] + formats[k].margin[SIDE_B];
                if (!merged) {
                    rows[c->row] = fz_max(rows[c->row], h);
                    continue;
                }
                // the last row starts below the merged cell, so the rows
                // above it have to be as tall as the cell
                for (r = c->row; r < c->row + c->rowspan - 1; r++) have += rows[r];
                if (h > have) {
                    r = c->row + c->rowspan - 2;
                    rows[r] += h - have;
                    t->rows[r].height = rows[r];
                }
            }
        }
    }
    fz_always(ctx) fz_free(ctx, rows);
    fz_catch(ctx) fz_rethrow(ctx);
}

static void write_cell_content(fz_context* ctx, docx* d, table* t, int k, int depth) {
    int origin = k;
    int wrote = 0;

    for (; k >= 0; k = t->cells[k].next) {
        fz_xml* tc = t->cells[k].tc;
        fz_xml* child;
        if (k != origin && !has_text(tc, 0)) continue;
        for (child = fz_xml_down(tc); child; child = fz_xml_next(child))
            wrote |= fz_xml_tag(child) && !fz_xml_is_tag(child, "tcPr");
        write_blocks(ctx, d, tc, depth + 1);
    }
    if (!wrote) fz_write_string(ctx, d->out, "<p>&#160;</p>");
}

static void write_cell(fz_context* ctx, docx* d, table* t, int k, const int* map, const cell_format* f,
                       const float* widths, float height, int depth) {
    tcell* c = &t->cells[k];
    int kinds[MAX_LAYERS];
    char css[CSS_LEN];
    border edges[4];
    float pad[4], width = 0, extra, outer_width = d->cell_width;
    int s, i;

    css[0] = 0;
    for (s = 0; s < 4; s++) {
        edges[s] = edge_to_draw(t, map, c, s);
        pad[s] = f->margin[s];
        if (edges[s].css)
            css_add(css, "border-%s-style:%s;border-%s-width:%gpt;border-%s-color:#%06x;", side_names[s], edges[s].css,
                    side_names[s], edges[s].width, side_names[s], edges[s].color < 0 ? 0 : edges[s].color);
    }
    if (widths) {
        for (i = 0; i < c->span; i++) width += widths[c->col + i];
        extra = (edges[SIDE_L].css ? edges[SIDE_L].width : 0) + (edges[SIDE_R].css ? edges[SIDE_R].width : 0);
        if (pad[SIDE_L] + pad[SIDE_R] + extra > width - 1) pad[SIDE_L] = pad[SIDE_R] = 0;
        width = fz_max(width - pad[SIDE_L] - pad[SIDE_R] - extra, 0.1f);
        css_add(css, "width:%gpt;", width);
    }
    css_add(css, "padding:%gpt %gpt %gpt %gpt;", pad[SIDE_T], pad[SIDE_R], pad[SIDE_B], pad[SIDE_L]);
    if (f->shading >= 0) css_add(css, "background-color:#%06x;", f->shading);
    if (f->valign) css_add(css, "vertical-align:%s;", f->valign == 1 ? "middle" : "bottom");
    if (height > 0) css_add(css, "height:%gpt;", height);

    fz_write_string(ctx, d->out, "<td");
    if (c->span > 1) fz_write_printf(ctx, d->out, " colspan=\"%d\"", c->span);
    if (c->rowspan > 1) fz_write_printf(ctx, d->out, " rowspan=\"%d\"", c->rowspan);
    fz_write_printf(ctx, d->out, " style=\"%s\">", css);

    d->cell_width = widths ? width : DEFAULT_TEXT_WIDTH / t->ncol;
    d->prev_after = 0;
    cell_layers(ctx, d, t, c, kinds);
    write_cell_content(ctx, d, t, k, depth);
    d->num_layers = 0;
    d->prev_after = 0;
    d->cell_width = outer_width;
    fz_write_string(ctx, d->out, "</td>");
}

static void write_empty_cell(fz_context* ctx, docx* d, int span) {
    if (span <= 0) return;
    fz_write_string(ctx, d->out, "<td");
    if (span > 1) fz_write_printf(ctx, d->out, " colspan=\"%d\"", span);
    fz_write_string(ctx, d->out, " style=\"padding:0\"></td>");
}

// A row's minimum height. The layout stretches a cell to it before aligning its
// text, so a cell aligned to the top has to carry it; returns that cell. When
// there is none, the alignment is done with padding.
static int row_height_cell(fz_context* ctx, docx* d, table* t, int r, cell_format* formats, const float* widths,
                           float height) {
    trow* row = &t->rows[r];
    int k, i;

    for (k = row->first; k < row->first + row->n; k++) {
        const tcell* c = &t->cells[k];
        if (!c->merged && c->rowspan == 1 && !formats[k].valign) return k;
    }
    for (k = row->first; k < row->first + row->n; k++) {
        tcell* c = &t->cells[k];
        cell_format* f = &formats[k];
        float width = 0, extra;
        if (c->merged || c->rowspan > 1) continue;
        for (i = 0; i < c->span; i++) width += widths ? widths[c->col + i] : DEFAULT_TEXT_WIDTH / t->ncol;
        width = fz_max(width - f->margin[SIDE_L] - f->margin[SIDE_R], 10);
        extra = height - f->margin[SIDE_T] - f->margin[SIDE_B];
        extra -= content_height(ctx, d, t, k, width);
        extra = fz_max(extra, 0);
        f->margin[SIDE_T] += f->valign == 1 ? extra / 2 : extra;
        if (f->valign == 1) f->margin[SIDE_B] += extra / 2;
        f->valign = 0;
    }
    return -1;
}

static void write_row(fz_context* ctx, docx* d, table* t, int r, const int* map, cell_format* formats,
                      const float* widths, int depth) {
    trow* row = &t->rows[r];
    fz_xml* height = fz_xml_find_down(fz_xml_find_down(row->tr, "trPr"), "trHeight");
    float h = fz_max(fz_min(twips(att(ctx, height, "val")), 1584), row->height);
    int k, col = 0, tall = -1;

    // the layout takes a minimum only, so "exact" is one too
    if (h > 0) tall = row_height_cell(ctx, d, t, r, formats, widths, h);
    fz_write_string(ctx, d->out, "<tr>");
    write_marks(ctx, d, t, row->marks_end);
    for (k = row->first; k < row->first + row->n; k++) {
        tcell* c = &t->cells[k];
        int above, i;
        if (c->merged) continue;
        // columns nothing covers, here or from above, need a place holder
        for (i = col; i < c->col;) {
            above = map[r * t->ncol + i];
            if (above >= 0 && t->cells[above].row < r) {
                i++;
                continue;
            }
            {
                int j = i + 1;
                while (j < c->col && map[r * t->ncol + j] < 0) j++;
                write_empty_cell(ctx, d, j - i);
                i = j;
            }
        }
        write_cell(ctx, d, t, k, map, &formats[k], widths, k == tall ? h : 0, depth);
        col = c->col + c->span;
    }
    fz_write_string(ctx, d->out, "</tr>");
}

static void load_table_style(fz_context* ctx, docx* d, table* t) {
    style* s = find_style(d, child_val(ctx, t->tbl_pr, "tblStyle"));
    fz_xml* look = fz_xml_find_down(t->tbl_pr, "tblLook");
    static const struct {
        const char* name;
        int bit;
    } flags[] = {{"firstRow", LOOK_FIRST_ROW},  {"lastRow", LOOK_LAST_ROW}, {"firstColumn", LOOK_FIRST_COL},
                 {"lastColumn", LOOK_LAST_COL}, {"noHBand", LOOK_NO_HBAND}, {"noVBand", LOOK_NO_VBAND}};
    const char* v = att(ctx, look, "val");
    int i;

    if (!s) s = d->def_table;
    t->num_chain = s ? fz_mini(style_chain(ctx, d, s, t->chain), MAX_TABLE_CHAIN) : 0;
    if (v) t->look = (int)strtol(v, NULL, 16);
    for (i = 0; i < (int)nelem(flags); i++) {
        v = att(ctx, look, flags[i].name);
        if (!v) continue;
        if (!strcmp(v, "1") || !strcmp(v, "true") || !strcmp(v, "on"))
            t->look |= flags[i].bit;
        else
            t->look &= ~flags[i].bit;
    }
    t->row_band = t->col_band = 1;
    for (i = t->num_chain - 1; i >= 0; i--) {
        fz_xml* pr = fz_xml_find_down(t->chain[i]->node, "tblPr");
        const char* rows = child_val(ctx, pr, "tblStyleRowBandSize");
        const char* cols = child_val(ctx, pr, "tblStyleColBandSize");
        if (rows) t->row_band = bounded_int(rows, 1, MAX_COUNTER);
        if (cols) t->col_band = bounded_int(cols, 1, MAX_COUNTER);
    }
}

// a property of the table, else of its style
static fz_xml* table_pr(table* t, const char* tag) {
    fz_xml* node = fz_xml_find_down(t->tbl_pr, tag);
    int i;
    for (i = 0; !node && i < t->num_chain; i++)
        node = fz_xml_find_down(fz_xml_find_down(t->chain[i]->node, "tblPr"), tag);
    return node;
}

static void write_table_element(fz_context* ctx, docx* d, fz_xml* tbl, table* t, int* map, cell_format* formats,
                                int depth) {
    float widths[MAX_COLS];
    float indent_by, total = 0, avail = d->table_depth > 1 ? d->cell_width : d->text_width;
    const char* jc = att(ctx, table_pr(t, "jc"), "val");
    fz_xml* ind = table_pr(t, "tblInd");
    const char* type = att(ctx, ind, "type");
    int sized, sizing = 0, i, k, r;
    char css[CSS_LEN];

    indent_by = !type || !strcmp(type, "dxa") ? bounded(twips(att(ctx, ind, "w")), -144, 1000) : 0;
    if (jc && (!strcmp(jc, "center") || !strcmp(jc, "right") || !strcmp(jc, "end"))) indent_by = 0;
    format_cells(ctx, d, t, map, formats);
    sized = column_widths(ctx, d, tbl, t, widths, indent_by);
    for (i = 0; i < t->ncol && sized; i++) total += widths[i];
    fit_merged_cells(ctx, d, t, formats, sized ? widths : NULL);

    css[0] = 0;
    css_add(css, "border-collapse:separate;border-spacing:0;");
    if (jc && !strcmp(jc, "center"))
        css_add(css, "margin:0 auto;");
    else if (jc && (!strcmp(jc, "right") || !strcmp(jc, "end")))
        css_add(css, "margin:0 0 0 %gpt;", sized && avail > total ? avail - total : 0);
    else
        css_add(css, "margin:0 0 0 %gpt;", indent_by);
    fz_write_printf(ctx, d->out, "<table style=\"%s\">", css);

    // a column no single cell covers gets its width from a row of nothing
    for (i = 0; i < t->ncol && sized && !sizing; i++) {
        sizing = 1;
        for (k = 0; k < t->num_cells; k++) {
            const tcell* c = &t->cells[k];
            if (!c->merged && c->col == i && c->span == 1) {
                sizing = 0;
                break;
            }
        }
    }
    if (sizing) {
        fz_write_string(ctx, d->out, "<tr>");
        for (i = 0; i < t->ncol; i++)
            fz_write_printf(ctx, d->out, "<td style=\"padding:0;width:%gpt\"></td>", widths[i]);
        fz_write_string(ctx, d->out, "</tr>");
    }
    for (r = 0; r < t->num_rows; r++) write_row(ctx, d, t, r, map, formats, sized ? widths : NULL, depth);
    fz_write_string(ctx, d->out, "</table>\n");
}

static void write_table(fz_context* ctx, docx* d, fz_xml* tbl, int depth) {
    table t;
    int* map = NULL;
    cell_format* formats = NULL;
    fz_xml** outer_layers = NULL;
    int outer_num = d->num_layers;
    int i, fallback;

    if (depth > MAX_DEPTH) return;
    memset(&t, 0, sizeof t);
    t.tbl_pr = fz_xml_find_down(tbl, "tblPr");
    prune(t.tbl_pr, MAX_DEPTH - 8); // looked up for every cell; it is shallow

    fz_var(map);
    fz_var(formats);
    fz_var(outer_layers);
    fz_var(t);

    fz_try(ctx) {
        fallback = d->table_depth >= MAX_TABLE_DEPTH;
        if (!fallback) {
            collect_table(ctx, d, &t, tbl, 0, 0);
            if (!t.too_big) place_cells(ctx, &t);
            if (!t.too_big) drop_empty_rows(ctx, &t);
            fallback = t.too_big || (size_t)t.num_rows * t.ncol > MAX_GRID_CELLS;
        }
        if (fallback) {
            // its text as paragraphs
            write_blocks(ctx, d, tbl, depth + 1);
            break;
        }
        // a page break waiting for the next paragraph goes before the table
        if (!d->table_depth && d->page_break && d->has_content) {
            fz_write_string(ctx, d->out, "<div style=\"page-break-after:always\"></div>\n");
            d->prev_after = 0;
        }
        if (!d->table_depth) d->page_break = 0;
        if (t.num_rows && t.ncol) {
            load_table_style(ctx, d, &t);
            // the enclosing cell's style is restored for what follows the table
            outer_layers = fz_malloc_array(ctx, MAX_LAYERS, fz_xml*);
            memcpy(outer_layers, d->layers, outer_num * sizeof *d->layers);
            map = fz_malloc_array(ctx, t.num_rows * t.ncol, int);
            formats = fz_malloc_array(ctx, t.num_cells, cell_format);
            memset(formats, 0, t.num_cells * sizeof *formats);
            d->table_depth++;
            write_table_element(ctx, d, tbl, &t, map, formats, depth);
            d->table_depth--;
            d->has_content = 1;
            memcpy(d->layers, outer_layers, outer_num * sizeof *d->layers);
            d->num_layers = outer_num;
        }
        // those after the last row
        write_marks(ctx, d, &t, t.num_marks);
        for (i = 0; i < t.num_stray; i++) {
            if (fz_xml_is_tag(t.stray[i], "p"))
                write_paragraph(ctx, d, t.stray[i], depth + 1);
            else
                write_table(ctx, d, t.stray[i], depth + 1);
        }
    }
    fz_always(ctx) {
        fz_free(ctx, t.rows);
        fz_free(ctx, t.cells);
        fz_free(ctx, t.marks);
        fz_free(ctx, map);
        fz_free(ctx, formats);
        fz_free(ctx, outer_layers);
    }
    fz_catch(ctx) fz_rethrow(ctx);
}

typedef struct {
    const char* id;
    fz_xml* node;
} note;

static int cmp_note(const void* a, const void* b) {
    return strcmp(((const note*)a)->id, ((const note*)b)->id);
}

// the referenced foot- or endnotes, at the end of the document
static void write_notes(fz_context* ctx, docx* d, fz_xml* xml, int is_endnote) {
    const char* tag = is_endnote ? "endnote" : "footnote";
    fz_xml* root = fz_xml_root(xml);
    fz_xml* node;
    note* notes;
    int i, n = 0, max = 0;

    if (!root || !d->num_notes) return;
    for (node = fz_xml_find_down(root, tag); node && max < MAX_NOTES; node = fz_xml_find_next(node, tag)) max++;
    if (!max) return;
    notes = fz_malloc_array(ctx, max, note);
    for (node = fz_xml_find_down(root, tag); node && n < max; node = fz_xml_find_next(node, tag)) {
        notes[n].id = att(ctx, node, "id");
        notes[n].node = node;
        if (notes[n].id && !att(ctx, node, "type")) n++;
    }
    qsort(notes, n, sizeof(note), cmp_note);

    fz_try(ctx) {
        for (i = 0; i < d->num_notes; i++) {
            note key, *found;
            if (d->notes[i].is_endnote != is_endnote) continue;
            key.id = d->notes[i].id;
            found = bsearch(&key, notes, n, sizeof(note), cmp_note);
            if (!found || !found->node) continue;
            if (!d->has_rule) {
                // a thin line above the notes
                fz_write_string(ctx, d->out,
                                "<div style=\"margin:12pt 0 6pt 0;width:144pt;border-top-style:solid;"
                                "border-top-width:0.5pt\"></div>\n");
                d->has_rule = 1;
                d->prev_after = 0;
            }
            d->note_number = 1;
            d->note_index = i;
            d->note_label[0] = 0;
            if (d->notes[i].number >= 0)
                format_number(d->note_label, sizeof d->note_label, d->note_fmt[is_endnote], d->notes[i].number);
            add_pending(d, "nt", i);
            write_blocks(ctx, d, found->node, 0);
            found->node = NULL; // write each note once
        }
    }
    fz_always(ctx) fz_free(ctx, notes);
    fz_catch(ctx) fz_rethrow(ctx);
}

/* package */

// Some tools name the zip entries with backslashes: the name the part has
static const char* entry_name(fz_context* ctx, fz_archive* arch, const char* path, char* buf, size_t size) {
    char* p;
    if (fz_has_archive_entry(ctx, arch, path)) return path;
    fz_strlcpy(buf, path, size);
    for (p = buf; *p; p++)
        if (*p == '/') *p = '\\';
    return fz_has_archive_entry(ctx, arch, buf) ? buf : path;
}

// A part of the package that the document can do without: NULL if it is
// missing or broken
static fz_xml* load_part(fz_context* ctx, fz_archive* arch, const char* path, int preserve_white) {
    fz_xml* xml = NULL;
    fz_var(xml);
    fz_try(ctx) {
        char buf[1100];
        const char* name = entry_name(ctx, arch, path, buf, sizeof buf);
        xml = fz_try_parse_xml_archive_entry(ctx, arch, name, preserve_white);
    }
    fz_catch(ctx) {
        fz_rethrow_if(ctx, FZ_ERROR_TRYLATER);
        fz_rethrow_if(ctx, FZ_ERROR_SYSTEM);
        fz_report_error(ctx);
        fz_warn(ctx, "docx: ignoring broken %s", path);
        xml = NULL;
    }
    return xml;
}

// path of a relationship target, relative to the folder of its source part
static void part_path(char* path, size_t size, const char* dir, const char* target) {
    if (target[0] == '/')
        fz_strlcpy(path, target + 1, size);
    else
        fz_snprintf(path, size, "%s%s", dir, target);
    fz_cleanname(path);
}

// target of the first relationship whose type ends with "/type"
static const char* rel_target(fz_xml* rels, const char* type) {
    fz_xml* node = fz_xml_find_down(fz_xml_root(rels), "Relationship");
    size_t n = strlen(type);
    for (; node; node = fz_xml_find_next(node, "Relationship")) {
        const char* t = fz_xml_att(node, "Type");
        size_t len = t ? strlen(t) : 0;
        if (len > n && t[len - n - 1] == '/' && !strcmp(t + len - n, type)) return fz_xml_att(node, "Target");
    }
    return NULL;
}

// is the package plainly a Word one: by content type, or parts in word/
static int is_word_package(fz_context* ctx, fz_archive* arch) {
    fz_xml* types = load_part(ctx, arch, "[Content_Types].xml", 0);
    fz_xml* node = fz_xml_find_down(fz_xml_root(types), "Override");
    int i, n, found = 0;

    for (; node && !found; node = fz_xml_find_next(node, "Override")) {
        // parts only: an embedded document's type doesn't end in +xml
        const char* type = fz_xml_att(node, "ContentType");
        found = type && (strstr(type, "wordprocessingml") || strstr(type, "ms-word")) && strstr(type, "+xml");
    }
    fz_drop_xml(ctx, types);
    n = found ? 0 : fz_count_archive_entries(ctx, arch);
    for (i = 0; i < n && !found; i++) {
        const char* name = fz_list_archive_entry(ctx, arch, i);
        found = name && !strncmp(name, "word", 4) && (name[4] == '/' || name[4] == '\\');
    }
    return found;
}

// The main part of a DOCX, NULL if the package is something else; throws for a
// Word package without a usable one. path gets its name in the archive.
static fz_xml* load_document(fz_context* ctx, fz_archive* arch, char* path, size_t size) {
    fz_xml *rels, *xml, *root;
    const char* target;

    if (fz_has_archive_entry(ctx, arch, "META-INF/container.xml")) return NULL; // HWPX

    fz_strlcpy(path, "word/document.xml", size);
    rels = load_part(ctx, arch, "_rels/.rels", 0);
    target = rel_target(rels, "officeDocument");
    if (target) part_path(path, size, "", target);
    fz_drop_xml(ctx, rels);

    xml = load_part(ctx, arch, path, 1);
    root = fz_xml_root(xml);
    if (fz_xml_is_tag(root, "document")) return xml;
    // XLSX and PPTX
    if (fz_xml_is_tag(root, "workbook") || fz_xml_is_tag(root, "presentation")) {
        fz_drop_xml(ctx, xml);
        return NULL;
    }
    fz_drop_xml(ctx, xml);
    if (!is_word_package(ctx, arch)) return NULL;
    // MuPDF's own converter, the caller's next try, can loop on these
    fz_throw(ctx, FZ_ERROR_FORMAT, "not a Word document");
}

static fz_xml* load_related(fz_context* ctx, fz_archive* arch, fz_xml* rels, const char* dir, const char* type,
                            const char* fallback, int preserve_white) {
    const char* target = rel_target(rels, type);
    char path[1024];
    part_path(path, sizeof path, dir, target ? target : fallback);
    return load_part(ctx, arch, path, preserve_white);
}

// the relationships of a notes part, for the links in it
static fz_xml* load_note_rels(fz_context* ctx, fz_archive* arch, fz_xml* rels, const char* dir, const char* type,
                              const char* fallback, rel_table* table) {
    const char* target = rel_target(rels, type);
    char path[1024], rels_path[1100];
    char* name;
    part_path(path, sizeof path, dir, target ? target : fallback);
    name = strrchr(path, '/');
    name = name ? name + 1 : path;
    fz_snprintf(table->dir, sizeof table->dir, "%.*s", (int)(name - path), path);
    fz_snprintf(rels_path, sizeof rels_path, "%.*s_rels/%s.rels", (int)(name - path), path, name);
    return load_part(ctx, arch, rels_path, 0);
}

typedef struct {
    float w, h; // 0 if the section doesn't say
    float margin[4];
} page_setup;

static void read_page_setup(fz_context* ctx, fz_xml* xml, page_setup* page) {
    // the first one in the file ends the first section
    fz_xml* sect = fz_xml_find_dfs(fz_xml_root(xml), "sectPr", NULL, NULL);
    fz_xml* size = fz_xml_find_down(sect, "pgSz");
    fz_xml* mar = fz_xml_find_down(sect, "pgMar");
    static const char* sides[4] = {"top", "right", "bottom", "left"};
    float w = twips(att(ctx, size, "w"));
    float h = twips(att(ctx, size, "h"));
    int i;

    memset(page, 0, sizeof *page);
    if (w >= 144 && h >= 144) {
        page->w = w;
        page->h = h;
    }
    for (i = 0; i < 4; i++) {
        const char* v = att(ctx, mar, sides[i]);
        // a negative top or bottom margin lets the header overlap the text
        page->margin[i] = v ? fz_abs(twips(v)) : 72;
    }
    page->margin[SIDE_L] += fz_abs(twips(att(ctx, mar, "gutter")));
    // leave room for text
    if (page->w) {
        page->margin[SIDE_L] = fz_min(page->margin[SIDE_L], page->w / 3);
        page->margin[SIDE_R] = fz_min(page->margin[SIDE_R], page->w / 3);
        page->margin[SIDE_T] = fz_min(page->margin[SIDE_T], page->h / 3);
        page->margin[SIDE_B] = fz_min(page->margin[SIDE_B], page->h / 3);
    }
}

static void write_title(fz_context* ctx, fz_output* out, fz_archive* arch) {
    fz_xml* core = load_part(ctx, arch, "docProps/core.xml", 1);
    fz_try(ctx) {
        const char* title = fz_xml_text(fz_xml_down(fz_xml_find_down(fz_xml_root(core), "title")));
        if (title) {
            fz_write_string(ctx, out, "<title>");
            write_escaped(ctx, out, title);
            fz_write_string(ctx, out, "</title>");
        }
    }
    fz_always(ctx) fz_drop_xml(ctx, core);
    fz_catch(ctx) fz_rethrow(ctx);
}

// number format and start of foot- and endnotes: the document settings, or the
// first section's
static void read_note_setup(fz_context* ctx, docx* d, fz_xml* document) {
    fz_xml* sect = fz_xml_find_dfs(fz_xml_root(document), "sectPr", NULL, NULL);
    int i, k;

    for (i = 0; i < 2; i++) {
        const char* tag = i ? "endnotePr" : "footnotePr";
        fz_xml* from[2];
        from[0] = fz_xml_find_down(fz_xml_root(d->settings_xml), tag);
        from[1] = fz_xml_find_down(sect, tag);
        d->note_fmt[i] = i ? "lowerRoman" : "decimal";
        d->note_start[i] = 1;
        for (k = 0; k < 2; k++) {
            const char* fmt = child_val(ctx, from[k], "numFmt");
            const char* start = child_val(ctx, from[k], "numStart");
            if (fmt) d->note_fmt[i] = fmt;
            if (start) d->note_start[i] = (int)number(start, 0, MAX_COUNTER);
        }
    }
}

static void write_document(fz_context* ctx, docx* d, fz_archive* arch, fz_xml* document) {
    page_setup page;
    char css[CSS_LEN];
    run_props* body = &d->body;

    // docDefaults; Word's own defaults are 10pt Times New Roman
    *body = d->defaults_r;
    if (body->size == 0) body->size = 10;
    if (!body->font) body->font = "Times New Roman";
    body->vert = VERT_BASE;

    read_page_setup(ctx, document, &page);
    css[0] = 0;
    css_add(css, "font-size:%gpt;", body->size);
    css_add_font(css, body->font);
    if (body->b == 1) css_add(css, "font-weight:bold;");
    if (body->i == 1) css_add(css, "font-style:italic;");
    css_add(css, "color:#%06x;", text_color(body));

    fz_write_string(ctx, d->out, "<html><head>");
    write_title(ctx, d->out, arch);
    fz_write_printf(ctx, d->out, "<style>@page{margin:%gpt %gpt %gpt %gpt}", page.margin[SIDE_T], page.margin[SIDE_R],
                    page.margin[SIDE_B], page.margin[SIDE_L]);
    fz_write_printf(ctx, d->out, "body{margin:0;%s}", css);
    // no newlines inside paragraphs: white space is kept
    fz_write_string(ctx, d->out,
                    "p,h1,h2,h3,h4,h5,h6{margin:0;white-space:pre-wrap}"
                    "h1,h2,h3,h4,h5,h6{font-size:1em;font-weight:inherit}"
                    // links look as the document formats them
                    "a:link{color:inherit;text-decoration:inherit}"
                    "</style></head><body>\n");

    d->text_width = page.w ? page.w - page.margin[SIDE_L] - page.margin[SIDE_R] : 0;
    d->page_height = page.h ? page.h - page.margin[SIDE_T] - page.margin[SIDE_B] : 0;
    d->cell_width = d->text_width;
    read_note_setup(ctx, d, document);
    d->rels = &d->doc_rels;
    collect_targets(ctx, d, fz_xml_root(document), 0);
    d->rels = &d->footnote_rels;
    collect_targets(ctx, d, fz_xml_root(d->footnotes_xml), 0);
    d->rels = &d->endnote_rels;
    collect_targets(ctx, d, fz_xml_root(d->endnotes_xml), 0);
    qsort(d->targets, d->num_targets, sizeof *d->targets, cmp_name);
    d->field_depth = d->unseparated = 0;

    d->rels = &d->doc_rels;
    {
        fz_xml* sect = fz_xml_find_dfs(fz_xml_root(document), "sectPr", NULL, NULL);
        while (sect && !is_section(sect)) sect = next_section(sect);
        d->line_pitch = line_pitch(ctx, sect);
    }
    write_blocks(ctx, d, fz_xml_find_down(fz_xml_root(document), "body"), 0);
    // a bookmark at the very end still needs a place
    if (d->num_pending) {
        fz_write_string(ctx, d->out, "<p>");
        write_anchors(ctx, d);
        fz_write_string(ctx, d->out, "</p>");
    }
    d->field_depth = d->unseparated = 0;
    d->rels = &d->footnote_rels;
    d->page_break = 0;
    d->cell_width = d->text_width;
    write_notes(ctx, d, d->footnotes_xml, 0);
    d->rels = &d->endnote_rels;
    write_notes(ctx, d, d->endnotes_xml, 1);

    fz_write_string(ctx, d->out, "</body></html>\n");
}

fz_buffer* docx_to_html(fz_context* ctx, fz_buffer* buf, fz_archive* zip) {
    fz_stream* stm = NULL;
    fz_archive* arch = NULL;
    fz_xml* document = NULL;
    fz_xml* rels = NULL;
    fz_buffer* res = NULL;
    docx d;
    char path[1024], dir[1024], rels_path[1100];
    char* slash;
    int i;

    memset(&d, 0, sizeof d);
    init_run_props(&d.defaults_r);
    init_para_props(&d.defaults_p);

    fz_var(stm);
    fz_var(arch);
    fz_var(document);
    fz_var(rels);
    fz_var(res);
    fz_var(d);

    fz_try(ctx) {
        if (buf) {
            stm = fz_open_buffer(ctx, buf);
            arch = fz_try_open_archive_with_stream(ctx, stm);
        } else
            arch = fz_keep_archive(ctx, zip);
        if (!arch) break;
        document = load_document(ctx, arch, path, sizeof path);
        if (!document) break;

        fz_strlcpy(dir, path, sizeof dir);
        slash = strrchr(dir, '/');
        if (slash)
            slash[1] = 0;
        else
            dir[0] = 0;
        fz_snprintf(rels_path, sizeof rels_path, "%s_rels/%s.rels", dir, path + strlen(dir));
        fz_strlcpy(d.doc_rels.dir, dir, sizeof d.doc_rels.dir);
        d.arch = arch;
        // the caller's empty archive takes the images, so the layout shares them
        if (buf && zip && !strcmp(fz_archive_format(ctx, zip), "tree")) d.store = zip;
        rels = load_part(ctx, arch, rels_path, 0);

        // the theme first: styles name its fonts
        d.theme_xml = load_related(ctx, arch, rels, dir, "theme", "theme/theme1.xml", 0);
        load_theme(ctx, &d);
        d.styles_xml = load_related(ctx, arch, rels, dir, "styles", "styles.xml", 0);
        prune(fz_xml_root(d.styles_xml), 0);
        load_styles(ctx, &d);
        d.footnotes_xml = load_related(ctx, arch, rels, dir, "footnotes", "footnotes.xml", 1);
        d.endnotes_xml = load_related(ctx, arch, rels, dir, "endnotes", "endnotes.xml", 1);
        d.numbering_xml = load_related(ctx, arch, rels, dir, "numbering", "numbering.xml", 0);
        prune(fz_xml_root(d.numbering_xml), 0);
        load_numbering(ctx, &d);
        d.settings_xml = load_related(ctx, arch, rels, dir, "settings", "settings.xml", 0);
        prune(fz_xml_root(rels), 0);
        load_rel_table(ctx, &d.doc_rels, rels);
        d.footnote_rels_xml = load_note_rels(ctx, arch, rels, dir, "footnotes", "footnotes.xml", &d.footnote_rels);
        prune(fz_xml_root(d.footnote_rels_xml), 0);
        load_rel_table(ctx, &d.footnote_rels, d.footnote_rels_xml);
        d.endnote_rels_xml = load_note_rels(ctx, arch, rels, dir, "endnotes", "endnotes.xml", &d.endnote_rels);
        prune(fz_xml_root(d.endnote_rels_xml), 0);
        load_rel_table(ctx, &d.endnote_rels, d.endnote_rels_xml);
        d.pool = fz_new_pool(ctx);
        d.url = fz_pool_alloc(ctx, d.pool, MAX_URL);
        d.anchor = fz_pool_alloc(ctx, d.pool, MAX_URL);
        d.href = fz_pool_alloc(ctx, d.pool, MAX_URL);
        d.fields = fz_malloc_array(ctx, MAX_FIELDS, field);
        d.layers = fz_malloc_array(ctx, MAX_LAYERS, fz_xml*);

        res = fz_new_buffer(ctx, 64 * 1024);
        d.out = fz_new_output_with_buffer(ctx, res);
        write_document(ctx, &d, arch, document);
        fz_close_output(ctx, d.out);
    }
    fz_always(ctx) {
        fz_drop_output(ctx, d.out);
        for (i = 0; i < d.num_media; i++) {
            fz_free(ctx, d.media[i].path);
            fz_drop_buffer(ctx, d.media[i].buf);
        }
        fz_free(ctx, d.media);
        fz_free(ctx, d.styles);
        fz_free(ctx, d.notes);
        fz_free(ctx, d.abstracts);
        fz_free(ctx, d.nums);
        fz_free(ctx, d.fields);
        fz_free(ctx, d.layers);
        fz_drop_pool(ctx, d.pool);
        fz_free(ctx, d.doc_rels.items);
        fz_free(ctx, d.footnote_rels.items);
        fz_free(ctx, d.endnote_rels.items);
        for (i = 0; i < d.num_targets; i++) fz_free(ctx, d.targets[i]);
        fz_free(ctx, d.targets);
        for (i = 0; i < d.num_fonts; i++) fz_drop_font(ctx, d.fonts[i].font);
        fz_drop_xml(ctx, d.numbering_xml);
        fz_drop_xml(ctx, d.settings_xml);
        fz_drop_xml(ctx, d.footnote_rels_xml);
        fz_drop_xml(ctx, d.endnote_rels_xml);
        fz_drop_xml(ctx, d.styles_xml);
        fz_drop_xml(ctx, d.theme_xml);
        fz_drop_xml(ctx, d.footnotes_xml);
        fz_drop_xml(ctx, d.endnotes_xml);
        fz_drop_xml(ctx, rels);
        fz_drop_xml(ctx, document);
        fz_drop_archive(ctx, arch);
        fz_drop_stream(ctx, stm);
    }
    fz_catch(ctx) {
        fz_drop_buffer(ctx, res);
        fz_rethrow(ctx);
    }
    return res;
}

int docx_page_size(fz_context* ctx, fz_stream* stm, float* w, float* h) {
    fz_archive* arch = NULL;
    fz_xml* document = NULL;
    page_setup page;
    char path[1024];
    unsigned char magic[2];
    int64_t pos = 0;
    int ok = 0;

    fz_var(arch);
    fz_var(document);
    fz_var(ok);
    fz_var(pos);

    fz_try(ctx) {
        size_t n;
        pos = fz_tell(ctx, stm);
        n = fz_read(ctx, stm, magic, 2);
        fz_seek(ctx, stm, pos, SEEK_SET);
        if (n != 2 || magic[0] != 'P' || magic[1] != 'K') break;
        arch = fz_try_open_archive_with_stream(ctx, stm);
        if (!arch) break;
        document = load_document(ctx, arch, path, sizeof path);
        if (!document) break;
        read_page_setup(ctx, document, &page);
        if (page.w) {
            *w = page.w;
            *h = page.h;
            ok = 1;
        }
    }
    fz_always(ctx) {
        fz_drop_xml(ctx, document);
        fz_drop_archive(ctx, arch);
    }
    fz_catch(ctx) {
        fz_rethrow_if(ctx, FZ_ERROR_TRYLATER);
        fz_rethrow_if(ctx, FZ_ERROR_SYSTEM);
        fz_report_error(ctx);
        ok = 0;
    }
    // opening the archive moved it
    fz_seek(ctx, stm, pos, SEEK_SET);
    return ok;
}
