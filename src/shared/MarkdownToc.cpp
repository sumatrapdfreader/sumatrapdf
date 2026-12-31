/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/DirScan.h"
#include "base/File.h"
#include "base/GuessFileType.h"

#include "base/HtmlTags.h"
#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "Theme.h"
#include "GumboHtmlParser.h"

extern "C" {
#include "cmark-gfm.h"
#include "cmark-gfm-core-extensions.h"
#include "node.h"
#include "texmath.h"
#include "autoheaderid.h"
}
#include "MarkdownToc.h"

static constexpr SeqStrings kMarkdownExtensions = ".md\0.markdown\0";
static constexpr SeqStrings kHtmlExtensions = ".html\0.htm\0.xhtml\0";

static Str FindFileExt(Str path, SeqStrings extensions) {
    for (Str ext = SeqStrFirst(extensions); ext; ext = SeqStrNext(ext)) {
        if (str::EndsWithI(path, ext)) {
            return ext;
        }
    }
    return {};
}

static void CollectMdInDir(Str dir, bool htmlMode, int depth, StrVec& out) {
    DirIter di(dir);
    di.includeDirs = depth != 0;
    for (DirIterEntry* de : di) {
        if (IsDirectory(de)) {
            CollectMdInDir(de->filePath, htmlMode, depth - 1, out);
        } else if (IsRegularFile(de) && FindFileExt(de->name, htmlMode ? kHtmlExtensions : kMarkdownExtensions)) {
            out.Append(de->filePath);
        }
    }
}

// Collect .md / .markdown (or, in htmlMode, .html / .htm / .xhtml) files under
// baseDir, at most two subdirectory levels deep.
void CollectMarkdownFiles(Str baseDir, Str openedFile, bool htmlMode, StrVec& filesOut) {
    filesOut.Reset();
    if (len(baseDir) == 0) {
        if (openedFile) {
            filesOut.Append(openedFile);
        }
        return;
    }

    constexpr int kMaxTocDirDepth = 2;
    CollectMdInDir(baseDir, htmlMode, kMaxTocDirDepth, filesOut);

    if (openedFile) {
        bool found = false;
        for (Str p : filesOut) {
            if (path::IsSame(p, openedFile)) {
                found = true;
                break;
            }
        }
        if (!found) {
            filesOut.Append(openedFile);
        }
    }

    Sort(&filesOut);
}

static void EnsureCmarkPluginsRegistered() {
    [[maybe_unused]] static const bool registered = [] {
        cmark_gfm_core_extensions_ensure_registered();
        return true;
    }();
}

static cmark_parser* CreateMarkdownParser(Str data) {
    EnsureCmarkPluginsRegistered();
    cmark_parser* parser = cmark_parser_new(CMARK_OPT_DEFAULT);

    // no "autoheaderid": its slug rules differ from GitHub's, so the ids it
    // makes don't match the "#anchor" links such documents carry.
    // AddHeadingAnchors() emits them instead (#5883).
    // "highlight" is ==marked== (Obsidian), not a GFM extension.
    // "math" is $TeX$ and $$TeX$$, as GitHub writes it (#6614), and LaTeX's
    // \(TeX\), \[TeX\] and \begin{align} etc.
    const char* exts[] = {"table", "strikethrough", "autolink", "tagfilter", "tasklist", "highlight", "math"};
    for (const char* ext : exts) {
        cmark_syntax_extension* syntax = cmark_find_syntax_extension(ext);
        if (syntax) {
            cmark_parser_attach_syntax_extension(parser, syntax);
        }
    }

    cmark_parser_feed(parser, data.s, (size_t)len(data));
    return parser;
}

// Share GitHub-style slugs between TOC links and heading anchors.
// The same function makes the ids of headings in mupdf's Markdown view
// (autoheaderid.c), so a "#café" link works in both.
static Str MarkdownHeadingSlug(Str title) {
    size_t n = 0;
    char* slug = cmark_gfm_heading_slug(title.s, (size_t)len(title), &n);
    if (!slug) {
        return {};
    }
    Str res = str::Dup(Str(slug, (int)n));
    cmark_get_default_mem_allocator()->free(slug);
    return res;
}

// cmark literals are length-prefixed and need not be NUL-terminated.
static Str CmarkLiteral(cmark_node* node) {
    cmark_chunk& chunk = node->as.literal;
    return chunk.data && chunk.len > 0 ? Str((char*)chunk.data, (int)chunk.len) : Str{};
}

static void AppendHeadingText(cmark_node* node, str::Builder* out) {
    cmark_node_type type = cmark_node_get_type(node);
    if (type == CMARK_NODE_TEXT || type == CMARK_NODE_CODE) {
        out->Append(CmarkLiteral(node));
        return;
    }
    if (cmark_gfm_extensions_is_math(node)) {
        // the TeX source: the TOC is plain text
        out->Append(Str((char*)node->content.ptr, (int)node->content.size));
        return;
    }
    for (cmark_node* child = cmark_node_first_child(node); child; child = cmark_node_next(child)) {
        AppendHeadingText(child, out);
    }
}

static Str ExtractHeadingTitle(cmark_node* heading) {
    str::Builder out;
    AppendHeadingText(heading, &out);
    return out.TakeStr();
}

template <typename F>
static void VisitMarkdownNodes(cmark_node* doc, cmark_node_type type, F visit) {
    cmark_iter* iter = cmark_iter_new(doc);
    cmark_event_type ev;
    while ((ev = cmark_iter_next(iter)) != CMARK_EVENT_DONE) {
        cmark_node* node = cmark_iter_get_node(iter);
        if (ev == CMARK_EVENT_ENTER && cmark_node_get_type(node) == type) {
            visit(node);
        }
    }
    cmark_iter_free(iter);
}

static void ParseMarkdownHeadings(Str data, Vec<MarkdownHeadingItem>& headingsOut) {
    VecReset(headingsOut);
    if (len(data) == 0) {
        return;
    }

    cmark_parser* parser = CreateMarkdownParser(data);
    cmark_node* doc = cmark_parser_finish(parser);
    cmark_parser_free(parser);
    if (!doc) {
        return;
    }

    VisitMarkdownNodes(doc, CMARK_NODE_HEADING, [&](cmark_node* node) {
        Str title = ExtractHeadingTitle(node);
        if (len(title) == 0) {
            return;
        }
        VecAppend(headingsOut, {title, MarkdownHeadingSlug(title), cmark_node_get_heading_level(node)});
    });
    cmark_node_free(doc);
}

// Extract <h1>..<h6> headings from HTML source, using each heading's id=""
// attribute (when present) as the in-page anchor. headingsOut items are heap-owned.
void ParseHtmlHeadingsData(Str data, Vec<MarkdownHeadingItem>& headingsOut) {
    VecReset(headingsOut);
    if (len(data) == 0) {
        return;
    }
    GumboHtmlParser parser(data);
    int headingLevel = 0;
    Str headingId;
    str::Builder text;
    HtmlToken* tok;
    while ((tok = parser.Next()) != nullptr) {
        if (tok->IsStartTag() && IsHeadingTag(tok->tag)) {
            headingLevel = (int)(tok->tag - Tag_H1) + 1;
            AttrInfo id = tok->GetAttrByName(StrL("id"));
            headingId = len(id.val) > 0 ? id.val : Str{};
            text.Reset();
            continue;
        }
        if (headingLevel == 0) {
            continue;
        }
        if (tok->IsText()) {
            text.Append(tok->s);
        } else if (tok->IsEndTag() && IsHeadingTag(tok->tag)) {
            // heap (not Temp) entity resolution: this runs on TOC worker threads
            // whose thread-local temp arena would leak on thread exit
            Str title = ResolveHtmlEntities(ToStr(text));
            str::TrimWSInPlace(title, str::TrimOpt::Both);
            if (len(title) > 0) {
                VecAppend(headingsOut, {title, str::Dup(headingId), headingLevel});
            } else {
                str::Free(title);
            }
            headingLevel = 0;
        }
    }
}

struct MdTocParseCtx {
    StrVec* files = nullptr;
    Vec<MarkdownFileToc>* tocs = nullptr;
    bool htmlMode = false;
    AtomicInt nextIdx;
};

static void MdTocParseWorker(MdTocParseCtx* ctx) {
    int n = len(*ctx->files);
    for (;;) {
        int i = AtomicIntInc(&ctx->nextIdx) - 1;
        if (i >= n) {
            break;
        }
        Str path = ctx->files->At(i);
        MarkdownFileToc* toc = &(*ctx->tocs)[i];
        toc->filePath = str::Dup(path);
        Str data = file::ReadFile(path);
        AutoFree dataOwner(data.s);
        if (ctx->htmlMode) {
            ParseHtmlHeadingsData(data, *toc->headings);
        } else {
            ParseMarkdownHeadings(data, *toc->headings);
        }
    }
}

// Parse headings from all files in parallel (up to CpuCoreCount() - 2 threads).
void ParseMarkdownTocsParallel(StrVec& files, bool htmlMode, Vec<MarkdownFileToc>& tocsOut) {
    int n = len(files);
    VecReset(tocsOut);
    if (n == 0) {
        return;
    }
    if (!VecResize(tocsOut, n)) {
        return;
    }
    for (MarkdownFileToc& toc : tocsOut) {
        toc.headings = new Vec<MarkdownHeadingItem>();
    }

    EnsureCmarkPluginsRegistered();

    MdTocParseCtx ctx;
    ctx.files = &files;
    ctx.tocs = &tocsOut;
    ctx.htmlMode = htmlMode;
    AtomicIntSet(&ctx.nextIdx, 0);

    int numThreads = ClampI(CpuCoreCount() - 2, 1, n);

    Vec<ThreadHandle> threads;
    for (int t = 0; t < numThreads; t++) {
        auto fn = MkFunc0(MdTocParseWorker, &ctx);
        VecAppend(threads, StartThread(fn, StrL("MdTocParse")));
    }
    for (ThreadHandle& h : threads) {
        JoinThread(&h, -1);
    }
}

static const char* kMarkdownPageCssFmt = R"(
:root { %s }
body { font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Helvetica, Arial, sans-serif; font-size: 16px;
  line-height: 1.5; color: var(--fg); background: var(--bg); margin: 0; padding: 2rem 3rem; max-width: 980px; }
a { color: var(--link); text-decoration: none; }
a:hover { text-decoration: underline; }
mark { background: var(--mark); color: var(--mark-fg); padding: 0 .15em; border-radius: .15em; }
h1,h2,h3,h4,h5,h6 { margin-top: 1.5rem; margin-bottom: 1rem; font-weight: 600; line-height: 1.25; }
h1 { font-size: 2em; border-bottom: 1px solid var(--border); padding-bottom: .3em; }
h2 { font-size: 1.5em; border-bottom: 1px solid var(--border); padding-bottom: .3em; }
code, pre { font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace; font-size: 85%%; }
pre { background: var(--code-bg); padding: 16px; overflow: auto; border-radius: 6px; }
code { background: var(--code-bg); padding: .2em .4em; border-radius: 6px; }
pre code { background: transparent; padding: 0; }
pre.mermaid { background: transparent; text-align: center; overflow: visible;
  --pele-bg: transparent; --pele-fg: var(--fg); --pele-muted: var(--muted); --pele-line: var(--fg);
  --pele-surface: var(--code-bg); --pele-surface-alt: var(--border); --pele-border: var(--border);
  --pele-accent: var(--link); }
pre.mermaid svg { max-width: 100%%; height: auto; }
.math-display { display: block; overflow-x: auto; margin: 1em 0; }
pre[data-lang]::before { content: attr(data-lang); display: block; margin-bottom: 8px; color: var(--muted);
  font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Helvetica, Arial, sans-serif; }
.code-block { position: relative; }
.code-copy { position: absolute; top: 8px; right: 8px; padding: 5px; line-height: 0; color: var(--muted);
  background: var(--code-bg); border: 1px solid var(--border); border-radius: 6px; cursor: pointer; opacity: 0; }
.code-block:hover .code-copy, .code-copy:focus-visible { opacity: 1; }
.code-copy:hover { color: var(--fg); }
::highlight(comment), ::highlight(quote) { color: var(--syntax-comment); }
::highlight(keyword), ::highlight(storage), ::highlight(at-rule), ::highlight(doctype), ::highlight(important),
  ::highlight(section) { color: var(--syntax-keyword); }
::highlight(string), ::highlight(regexp), ::highlight(attribute-value), ::highlight(link), ::highlight(raw)
  { color: var(--syntax-string); }
::highlight(numeric), ::highlight(boolean), ::highlight(constant), ::highlight(symbol), ::highlight(character-entity),
  ::highlight(anchor), ::highlight(entity) { color: var(--syntax-constant); }
::highlight(function), ::highlight(decorator), ::highlight(animation) { color: var(--syntax-function); }
::highlight(type), ::highlight(support), ::highlight(selector) { color: var(--syntax-type); }
::highlight(variable), ::highlight(interpolation) { color: var(--syntax-variable); }
::highlight(property), ::highlight(key), ::highlight(attribute-name) { color: var(--syntax-constant); }
::highlight(tag), ::highlight(inserted) { color: var(--syntax-tag); }
::highlight(deleted) { color: var(--syntax-keyword); }
blockquote { margin: 0; padding: 0 1em; color: var(--muted); border-left: .25em solid var(--border); }
table { border-collapse: collapse; }
table th, table td { border: 1px solid var(--border); padding: 6px 13px; }
img { max-width: 100%%; }
)";

struct CodeBlockCounts {
    int mermaid = 0;
    // ```math fences
    int math = 0;
    // fences that name a language other than mermaid: highlighted
    int withLang = 0;
    // fences without a language
    int plain = 0;
};

// cmark emits <pre><code class="language-mermaid">…</code></pre> for ```mermaid
// fences. Pele mounts <pre class="mermaid">. Other languages get
// <pre data-lang="python">, which the page shows as a label.
static CodeBlockCounts RewriteCodeBlocks(str::Builder& out, Str body) {
    CodeBlockCounts counts;
    for (Str rest = body; rest;) {
        Str after;
        if (!str::Cut(rest, StrL("<pre><code>"), nullptr, &after)) {
            break;
        }
        counts.plain++;
        rest = after;
    }

    const Str kOpen = StrL("<pre><code class=\"language-");
    const Str kCloseCodePre = StrL("</code></pre>");
    constexpr int kMaxFenceAttrLen = 64;

    Str rest = body;
    while (rest) {
        Str before, afterOpen;
        bool found = str::Cut(rest, kOpen, &before, &afterOpen);
        out.Append(before);
        if (!found) {
            break;
        }
        Str fromOpen(afterOpen.s - len(kOpen), len(afterOpen) + len(kOpen));
        Str attrs, content;
        if (!str::CutChar(afterOpen, '>', &attrs, &content) || len(attrs) > kMaxFenceAttrLen) {
            out.Append(kOpen);
            rest = afterOpen;
            continue;
        }

        int langLen = 0;
        while (langLen < len(attrs) && attrs.s[langLen] != '"' && attrs.s[langLen] != ' ') {
            langLen++;
        }
        Str lang(attrs.s, langLen);
        bool isMath = str::EqI(lang, StrL("math"));
        if (!isMath && !str::EqI(lang, StrL("mermaid"))) {
            // cmark has already HTML-escaped the language name
            out.Append(StrL("<pre data-lang=\""));
            out.Append(lang);
            out.Append(StrL("\"><code class=\"language-"));
            out.Append(Str(attrs.s, len(attrs) + 1));
            counts.withLang++;
            rest = content;
            continue;
        }

        Str block;
        if (!str::Cut(content, kCloseCodePre, &block, &rest)) {
            out.Append(fromOpen);
            break;
        }
        // cmark has already HTML-escaped the diagram or TeX text.
        if (isMath) {
            // ```math is display math, like $$...$$ (#6614)
            out.Append(StrL("<div class=\"math math-display\">"));
            out.Append(block);
            out.Append(StrL("</div>"));
            counts.math++;
            continue;
        }
        out.Append(StrL("<pre class=\"mermaid\">"));
        out.Append(block);
        out.Append(StrL("</pre>"));
        counts.mermaid++;
    }
    return counts;
}

// the math extension's spans (texmath.c) or a ```math fence
static bool BodyHasMath(Str body) {
    return str::Contains(body, StrL("<span class=\"math math-")) ||
           str::Contains(body, StrL("<pre><code class=\"language-math\">"));
}

// pele.min.js (Pele 1.13.0, a Mermaid renderer) lives in IDR_EMBEDDED_PAK and
// mermaid-run.js is kMermaidRunJs, both served from the markdown virtual host
// (GetDataForUrl). Not inline, so kMarkdownCsp can allow just these two scripts.
static const char kMermaidBootstrap[] =
    "\n<script src=\"" SUMATRA_MARKDOWN_HOST SUMATRA_MARKDOWN_PELE
    "\"></script>\n"
    "<script src=\"" SUMATRA_MARKDOWN_HOST SUMATRA_MARKDOWN_MERMAID "\"></script>\n";

static const char kMermaidRunJs[] = R"JS(
(function () {
  if (typeof pele === "undefined" || !pele.mount) return;
  document.querySelectorAll("pre.mermaid").forEach(function (el) {
    pele.mount(el, el.textContent);
  });
})();
)JS";

// Raw HTML in markdown is rendered (#6380), so the page must not run the
// document's script (e.g. <img onerror=...>): only our pele and code scripts.
static const char kMarkdownCsp[] =
    "<meta http-equiv=\"Content-Security-Policy\" content=\""
    "default-src 'self' data:; img-src * data:; media-src * data:; style-src 'self' 'unsafe-inline'; "
    "script-src " SUMATRA_MARKDOWN_HOST SUMATRA_MARKDOWN_PELE " " SUMATRA_MARKDOWN_HOST SUMATRA_MARKDOWN_MERMAID
    " " SUMATRA_MARKDOWN_HOST SUMATRA_MARKDOWN_HIGHLIGHT " " SUMATRA_MARKDOWN_HOST SUMATRA_MARKDOWN_CODE
    " " SUMATRA_MARKDOWN_HOST SUMATRA_MARKDOWN_TEMML " " SUMATRA_MARKDOWN_HOST SUMATRA_MARKDOWN_MATH
    "; "
    "object-src 'none'; frame-src 'none'; base-uri 'none'; form-action 'none'\">";

Str MermaidRunJs() {
    return Str(kMermaidRunJs, (int)(sizeof(kMermaidRunJs) - 1));
}

// temml.min.js and temml.css (Temml 0.14.0, TeX to MathML; ext/, in
// IDR_EMBEDDED_PAK) and math-run.js (kMathRunJs), from the markdown virtual
// host. The browser view draws the MathML with the system math font (#6614).
static const char kMathStylesheet[] =
    "<link rel=\"stylesheet\" href=\"" SUMATRA_MARKDOWN_HOST SUMATRA_MARKDOWN_TEMML_CSS "\">";
static const char kMathScripts[] = "<script src=\"" SUMATRA_MARKDOWN_HOST SUMATRA_MARKDOWN_TEMML
                                   "\"></script>\n"
                                   "<script src=\"" SUMATRA_MARKDOWN_HOST SUMATRA_MARKDOWN_MATH "\"></script>\n";

// Bad TeX shows as Temml's error message in place of the formula.
static const char kMathRunJs[] = R"JS(
(function () {
  if (typeof temml === "undefined" || !temml.render) return;
  document.querySelectorAll(".math-inline, .math-display").forEach(function (el) {
    var tex = el.textContent;
    try {
      temml.render(tex, el, { displayMode: el.classList.contains("math-display"), throwOnError: false });
    } catch (e) {
      el.textContent = tex;
    }
  });
})();
)JS";

Str MathRunJs() {
    return Str(kMathRunJs, (int)(sizeof(kMathRunJs) - 1));
}

// microlighter.min.js (ext/, in IDR_EMBEDDED_PAK) colors code blocks that name a
// language; code-run.js is kCodeRunJs. Both from the markdown virtual host.
static const char kCodeHighlightScript[] =
    "<script src=\"" SUMATRA_MARKDOWN_HOST SUMATRA_MARKDOWN_HIGHLIGHT "\"></script>\n";
static const char kCodeRunScript[] = "<script src=\"" SUMATRA_MARKDOWN_HOST SUMATRA_MARKDOWN_CODE "\"></script>\n";

// A copy button on every code block, then syntax coloring through the CSS Custom
// Highlight API (where missing, code stays plain).
static const char kCodeRunJs[] = R"JS(
(function () {
  var svg = '<svg width="16" height="16" viewBox="0 0 16 16" fill="currentColor" aria-hidden="true"><path d="';
  var copyIcon = svg + 'M0 6.75C0 5.78.78 5 1.75 5h1.5a.75.75 0 0 1 0 1.5h-1.5a.25.25 0 0 0-.25.25v7.5c0 .14.11.25.25.25h7.5a.25.25 0 0 0 .25-.25v-1.5a.75.75 0 0 1 1.5 0v1.5A1.75 1.75 0 0 1 9.25 16h-7.5A1.75 1.75 0 0 1 0 14.25Zm5-5C5 .78 5.78 0 6.75 0h7.5C15.22 0 16 .78 16 1.75v7.5A1.75 1.75 0 0 1 14.25 11h-7.5A1.75 1.75 0 0 1 5 9.25Zm1.75-.25a.25.25 0 0 0-.25.25v7.5c0 .14.11.25.25.25h7.5a.25.25 0 0 0 .25-.25v-7.5a.25.25 0 0 0-.25-.25Z"/></svg>';
  var doneIcon = svg + 'M13.78 4.22a.75.75 0 0 1 0 1.06l-7.25 7.25a.75.75 0 0 1-1.06 0L2.22 9.28a.75.75 0 0 1 1.06-1.06L6 10.94l6.72-6.72a.75.75 0 0 1 1.06 0Z"/></svg>';
  document.querySelectorAll("pre > code").forEach(function (code) {
    var pre = code.parentElement;
    var box = document.createElement("div");
    box.className = "code-block";
    pre.parentNode.insertBefore(box, pre);
    box.appendChild(pre);
    var btn = document.createElement("button");
    btn.type = "button";
    btn.className = "code-copy";
    btn.title = "Copy";
    btn.innerHTML = copyIcon;
    btn.addEventListener("click", function () {
      navigator.clipboard.writeText(code.textContent).then(function () {
        btn.innerHTML = doneIcon;
        setTimeout(function () { btn.innerHTML = copyIcon; }, 1500);
      });
    });
    box.appendChild(btn);
  });
  if (window.microlighter && window.CSS && CSS.highlights && window.Highlight) {
    microlighter.highlightAll().catch(function () {});
  }
})();
)JS";

Str CodeRunJs() {
    return Str(kCodeRunJs, (int)(sizeof(kCodeRunJs) - 1));
}

// page colors follow the document color mode: ThemePageRenderColors gives
// black-on-white (or FixedPageUI overrides) when DocumentColorsFollowTheme
// is off and theme-derived page colors when it's on
MarkdownColors GetMarkdownColors() {
    MarkdownColors c;
    Color fg = ThemePageRenderColors(c.bg);
    bool dark = !IsLightColor(c.bg);
    bool isDefault = (c.bg == kColWhite) && (fg == kColBlack);
    // the default black-on-white gets the classic GitHub palette
    c.fg = isDefault ? MkRgb(0x24, 0x29, 0x2f) : fg;
    c.link = dark ? MkRgb(0x44, 0x93, 0xf8) : MkRgb(0x09, 0x69, 0xda);
    c.muted = dark ? MkRgb(0x91, 0x98, 0xa1) : MkRgb(0x57, 0x60, 0x6a);
    c.border = isDefault ? MkRgb(0xd0, 0xd7, 0xde) : AccentColor(c.bg, 25);
    c.codeBg = isDefault ? MkRgb(0xf6, 0xf8, 0xfa) : AccentColor(c.bg, 8);
    c.mark = dark ? MkRgb(0xe6, 0xc2, 0x29) : MkRgb(0xff, 0xf8, 0xc5);
    c.markFg = dark ? MkRgb(0x1f, 0x23, 0x28) : c.fg;
    return c;
}

static TempStr MarkdownPageCssTemp() {
    MarkdownColors c = GetMarkdownColors();
    bool dark = !IsLightColor(c.bg);
    TempStr cssVars =
        fmt("--bg:%s; --fg:%s; --link:%s; --muted:%s; --border:%s; --code-bg:%s; --mark:%s; --mark-fg:%s;",
            ColorToCssTemp(c.bg), ColorToCssTemp(c.fg), ColorToCssTemp(c.link), ColorToCssTemp(c.muted),
            ColorToCssTemp(c.border), ColorToCssTemp(c.codeBg), ColorToCssTemp(c.mark), ColorToCssTemp(c.markFg));
    // code colors: GitHub's light or dark palette
    Str syntax = dark ? StrL(
                            "--syntax-comment:#8b949e; --syntax-keyword:#ff7b72; --syntax-string:#a5d6ff; "
                            "--syntax-constant:#79c0ff; --syntax-function:#d2a8ff; --syntax-type:#d2a8ff; "
                            "--syntax-variable:#ffa657; --syntax-tag:#7ee787;")
                      : StrL(
                            "--syntax-comment:#6e7781; --syntax-keyword:#cf222e; --syntax-string:#0a3069; "
                            "--syntax-constant:#0550ae; --syntax-function:#8250df; --syntax-type:#8250df; "
                            "--syntax-variable:#953800; --syntax-tag:#116329;");
    return fmt(kMarkdownPageCssFmt, str::JoinTemp(cssVars, StrL(" "), syntax));
}

// Markdown pages are exposed to WebView2 as generated .html resources. Keep
// relative links on that virtual resource graph instead of navigating to the
// source .md name.
static TempStr MarkdownLinkToHtmlTemp(Str url) {
    if (len(url) == 0 || url.s[0] == '#' || str::StartsWith(url, StrL("//"))) {
        return {};
    }

    Str path;
    str::CutChar(url, '?', &path, nullptr);
    str::CutChar(path, '#', &path, nullptr);
    if (str::ContainsChar(path, ':')) {
        return {};
    }

    Str ext = FindFileExt(path, kMarkdownExtensions);
    if (len(ext) == 0) {
        return {};
    }

    Str base(path.s, len(path) - len(ext));
    Str suffix(url.s + len(path), len(url) - len(path));
    return fmt("%s.html%s", base, suffix);
}

// Page.md next to the current note. ".md"/".markdown" is stripped and added
// back so RewriteMarkdownLinks can turn it into the virtual .html page.
// Another extension (Photo.png) is not a note. ".." would leave the folder.
static bool WikilinkNormalizePage(Str* page) {
    if (str::EndsWithI(*page, StrL(".markdown"))) {
        page->len -= 9;
    } else if (str::EndsWithI(*page, StrL(".md"))) {
        page->len -= 3;
    } else {
        Str last = *page;
        for (int i = 0; i < len(*page); i++) {
            if (page->s[i] == '/') {
                last = Str(page->s + i + 1, len(*page) - i - 1);
            }
        }
        for (int i = 1; i < len(last); i++) {
            if (last.s[i] == '.') {
                return false;
            }
        }
    }
    return len(*page) > 0;
}

static Str WikilinkLastSeg(Str page) {
    int start = 0;
    for (int i = 0; i < len(page); i++) {
        if (page.s[i] == '/') {
            start = i + 1;
        }
    }
    return Str(page.s + start, len(page) - start);
}

static bool WikilinkAppendPage(str::Builder& url, Str page) {
    bool any = false;
    int start = 0;
    for (int i = 0; i <= len(page); i++) {
        if (i < len(page) && page.s[i] != '/') {
            continue;
        }
        Str seg(page.s + start, i - start);
        start = i + 1;
        if (str::Eq(seg, StrL("."))) {
            continue;
        }
        if (len(seg) == 0 || str::Eq(seg, StrL(".."))) {
            return false;
        }
        if (any && !url.AppendChar('/')) {
            return false;
        }
        if (!url.Append(seg)) {
            return false;
        }
        any = true;
    }
    return any && url.Append(StrL(".md"));
}

static bool WikilinkAppendHeading(str::Builder& url, Str heading) {
    str::TrimWsBoth(heading);
    if (len(heading) == 0) {
        return false;
    }
    Str slug = MarkdownHeadingSlug(heading);
    bool ok = len(slug) > 0 && url.AppendChar('#') && url.Append(slug);
    str::Free(slug);
    return ok;
}

// [[Page]], [[Page#Heading]], [[#Heading]], [[Page|alias]]. The brackets are
// plain text to cmark (and split across nodes until consolidated), so this is
// not an inline syntax extension. ![[embed]] stays text. Formatting inside
// the brackets splits the text run and is left unchanged.
static bool FillWikilink(Str inner, str::Builder& url, str::Builder& label) {
    str::TrimWsBoth(inner);
    if (len(inner) == 0 || str::ContainsChar(inner, '\n') || str::ContainsChar(inner, '\r') ||
        str::Contains(inner, StrL("#^"))) {
        return false;
    }
    Str target = inner;
    Str alias;
    if (str::CutChar(inner, '|', &target, &alias)) {
        str::TrimWsBoth(target);
        str::TrimWsBoth(alias);
    }
    if (len(target) == 0 || str::ContainsChar(target, ':') || str::ContainsChar(target, '\\') ||
        str::ContainsChar(target, '?') || str::ContainsChar(target, '*') || str::ContainsChar(target, '"') ||
        str::ContainsChar(target, '<') || str::ContainsChar(target, '>')) {
        return false;
    }

    if (target.s[0] == '#') {
        Str heading(target.s + 1, target.len - 1);
        str::TrimWsBoth(heading);
        if (!WikilinkAppendHeading(url, heading)) {
            return false;
        }
        return label.Append(len(alias) ? alias : heading);
    }

    Str page = target;
    Str heading;
    if (str::CutChar(target, '#', &page, &heading)) {
        str::TrimWsBoth(page);
        str::TrimWsBoth(heading);
    }
    if (len(page) == 0 || page.s[0] == '/' || !WikilinkNormalizePage(&page) || !WikilinkAppendPage(url, page)) {
        return false;
    }
    if (len(heading) > 0 && !WikilinkAppendHeading(url, heading)) {
        return false;
    }
    return label.Append(len(alias) ? alias : WikilinkLastSeg(page));
}

static cmark_node* WikilinkTextNode(Str s) {
    if (len(s) == 0) {
        return nullptr;
    }
    cmark_node* node = cmark_node_new(CMARK_NODE_TEXT);
    if (!node || !cmark_node_set_literal(node, CStrTemp(s))) {
        cmark_node_free(node);
        return nullptr;
    }
    return node;
}

static cmark_node* WikilinkLinkNode(Str url, Str label) {
    cmark_node* link = cmark_node_new(CMARK_NODE_LINK);
    cmark_node* text = WikilinkTextNode(label);
    if (!link || !text || !cmark_node_set_url(link, CStrTemp(url)) || !cmark_node_append_child(link, text)) {
        if (text && (!link || cmark_node_parent(text) != link)) {
            cmark_node_free(text);
        }
        cmark_node_free(link);
        return nullptr;
    }
    return link;
}

static bool WikilinkInsideLink(cmark_node* node) {
    for (cmark_node* parent = cmark_node_parent(node); parent; parent = cmark_node_parent(parent)) {
        cmark_node_type type = cmark_node_get_type(parent);
        if (type == CMARK_NODE_LINK || type == CMARK_NODE_IMAGE) {
            return true;
        }
    }
    return false;
}

static void RewriteWikilinkNode(cmark_node* text) {
    if (WikilinkInsideLink(text)) {
        return;
    }
    const char* lit = cmark_node_get_literal(text);
    if (!lit) {
        return;
    }
    int n = (int)strlen(lit);
    bool has = false;
    for (int i = 0; i + 1 < n; i++) {
        if (lit[i] == '[' && lit[i + 1] == '[') {
            has = true;
            break;
        }
    }
    if (!has) {
        return;
    }

    Vec<cmark_node*> nodes;
    int i = 0;
    int plain = 0;
    bool any = false;
    auto drop = [&]() {
        for (cmark_node* node : nodes) {
            cmark_node_free(node);
        }
    };
    while (i + 1 < n) {
        if (lit[i] != '[' || lit[i + 1] != '[') {
            i++;
            continue;
        }
        if (i > 0 && lit[i - 1] == '!') {
            i += 2;
            continue;
        }
        int close = -1;
        for (int j = i + 2; j + 1 < n; j++) {
            if (lit[j] == '\n' || lit[j] == '\r') {
                break;
            }
            if (lit[j] == ']' && lit[j + 1] == ']') {
                close = j;
                break;
            }
        }
        if (close < 0) {
            i += 2;
            continue;
        }
        str::Builder url;
        str::Builder label;
        if (!FillWikilink(Str(lit + i + 2, close - (i + 2)), url, label)) {
            i += 2;
            continue;
        }
        if (i > plain) {
            cmark_node* lead = WikilinkTextNode(Str(lit + plain, i - plain));
            if (!lead) {
                drop();
                return;
            }
            VecAppend(nodes, lead);
        }
        cmark_node* link = WikilinkLinkNode(ToStr(url), ToStr(label));
        if (!link) {
            drop();
            return;
        }
        VecAppend(nodes, link);
        any = true;
        i = close + 2;
        plain = i;
    }
    if (!any) {
        drop();
        return;
    }
    if (plain < n) {
        cmark_node* tail = WikilinkTextNode(Str(lit + plain, n - plain));
        if (!tail) {
            drop();
            return;
        }
        VecAppend(nodes, tail);
    }
    for (cmark_node* node : nodes) {
        if (!cmark_node_insert_before(text, node)) {
            cmark_node_free(node);
        }
    }
    cmark_node_free(text);
}

static void RewriteWikilinks(cmark_node* doc) {
    Vec<cmark_node*> texts;
    VisitMarkdownNodes(doc, CMARK_NODE_TEXT, [&](cmark_node* node) { VecAppend(texts, node); });
    for (cmark_node* node : texts) {
        RewriteWikilinkNode(node);
    }
}

static void RewriteMarkdownLinks(cmark_node* doc) {
    VisitMarkdownNodes(doc, CMARK_NODE_LINK, [](cmark_node* node) {
        const char* url = cmark_node_get_url(node);
        if (!url) {
            return;
        }
        TempStr htmlUrl = MarkdownLinkToHtmlTemp(Str(url));
        if (htmlUrl) {
            cmark_node_set_url(node, CStrTemp(htmlUrl));
        }
    });
}

static bool IsSafeAnchorId(Str id) {
    if (len(id) == 0) {
        return false;
    }
    for (int i = 0; i < id.len; i++) {
        char c = id.s[i];
        bool isAlphaNum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!isAlphaNum && c != '-' && c != '_' && c != ':' && c != '.') {
            return false;
        }
    }
    return true;
}

static bool ParseSafeAnchor(Str html, Str suffix, Str* idOut) {
    str::TrimWsBoth(html);
    Str prefix = StrL("<a id=\"");
    if (!str::TrimPrefix(html, prefix) || !str::EndsWith(html, suffix)) {
        return false;
    }
    Str id(html.s, html.len - suffix.len);
    if (!IsSafeAnchorId(id)) {
        return false;
    }
    *idOut = id;
    return true;
}

static bool InsertSafeAnchorBefore(cmark_node* target, cmark_node_type type, Str id) {
    cmark_node* node = cmark_node_new(type);
    if (!node) {
        return false;
    }
    TempStr html = fmt("<a id=\"%s\"></a>", id);
    if (!cmark_node_set_on_enter(node, CStrTemp(html)) || !cmark_node_insert_before(target, node)) {
        cmark_node_free(node);
        return false;
    }
    return true;
}

// cmark's safe renderer drops all raw HTML. Preserve empty anchors with a
// strictly validated id so links in generated reports keep working without
// enabling arbitrary HTML in WebView2.
static void PreserveSafeEmptyAnchors(cmark_node* parent) {
    for (cmark_node* node = cmark_node_first_child(parent); node;) {
        cmark_node* next = cmark_node_next(node);
        cmark_node_type type = cmark_node_get_type(node);
        if (type != CMARK_NODE_HTML_BLOCK && type != CMARK_NODE_HTML_INLINE) {
            PreserveSafeEmptyAnchors(node);
            node = next;
            continue;
        }

        Str raw = CmarkLiteral(node);
        Str id;
        cmark_node* close = nullptr;
        bool matched = ParseSafeAnchor(raw, StrL("\"></a>"), &id);
        if (!matched && type == CMARK_NODE_HTML_INLINE && ParseSafeAnchor(raw, StrL("\">"), &id) && next &&
            cmark_node_get_type(next) == CMARK_NODE_HTML_INLINE) {
            Str closeRaw = CmarkLiteral(next);
            str::TrimWsBoth(closeRaw);
            if (str::Eq(closeRaw, StrL("</a>"))) {
                close = next;
                next = cmark_node_next(close);
                matched = true;
            }
        }
        if (matched) {
            cmark_node_type customType =
                type == CMARK_NODE_HTML_BLOCK ? CMARK_NODE_CUSTOM_BLOCK : CMARK_NODE_CUSTOM_INLINE;
            if (InsertSafeAnchorBefore(node, customType, id)) {
                cmark_node_free(node);
                if (close) {
                    cmark_node_free(close);
                }
            }
        }
        node = next;
    }
}

// Give headings anchors with the TOC's slugs so links like "#intr_state"
// reach their headings through cmark's safe renderer (#5883).
static void AddHeadingAnchors(cmark_node* doc) {
    // all headings, like the TOC (nested in lists and quotes too); collected
    // first so inserting doesn't disturb the tree walk
    Vec<cmark_node*> headings;
    VisitMarkdownNodes(doc, CMARK_NODE_HEADING, [&](cmark_node* node) { VecAppend(headings, node); });
    for (cmark_node* node : headings) {
        Str title = ExtractHeadingTitle(node);
        if (len(title) == 0) {
            continue;
        }
        Str slug = MarkdownHeadingSlug(title);
        if (slug) {
            InsertSafeAnchorBefore(node, CMARK_NODE_CUSTOM_BLOCK, slug);
        }
        str::Free(slug);
        str::Free(title);
    }
}

static char* MarkdownToHtmlBody(Str markdown, int options = CMARK_OPT_DEFAULT) {
    if (len(markdown) == 0) {
        return nullptr;
    }

    cmark_parser* parser = CreateMarkdownParser(markdown);
    cmark_node* doc = cmark_parser_finish(parser);
    if (!doc) {
        cmark_parser_free(parser);
        return nullptr;
    }

    // [[Page]] is several text nodes ([ [ Page ] ]) until they are joined.
    cmark_consolidate_text_nodes(doc);
    RewriteWikilinks(doc);
    RewriteMarkdownLinks(doc);
    PreserveSafeEmptyAnchors(doc);
    AddHeadingAnchors(doc);

    // Render before cmark_parser_free(); the extensions list is owned by the parser.
    cmark_llist* extensions = cmark_parser_get_syntax_extensions(parser);
    char* body = cmark_render_html(doc, options, extensions);
    cmark_parser_free(parser);
    cmark_node_free(doc);
    return body;
}

TempStr BrowserTypographyCssTemp(const WebDocStyle& style) {
    str::Builder css;
    if (style.fontName) {
        // A CSS escape also keeps '<' from ending the HTML style element.
        TempStr font = str::ReplaceTemp(style.fontName, StrL("<"), StrL("\\3c "));
        css.Append(
            fmt("body, body :where(:not(pre, code, kbd, samp, tt, svg, math,"
                "pre *, code *, kbd *, samp *, tt *, svg *, math *))"
                " { font-family: \"%s\" !important; }\n",
                font));
    }
    css.Append(WebDocMetricsCssTemp(style, style.fontSize));
    if (style.maxContentWidth > 0) {
        css.Append(fmt("body { max-width: %dpx !important; }\n", style.maxContentWidth));
    }
    return str::DupTemp(ToStr(css));
}

// PDF text is data, not a Markdown file with scripts, diagrams or resources.
// Allow the two inline tags the text extractor emits for footnote markers
// and subscripts. Use cmark's safe renderer for everything else.
Str ReadModeHtmlPage(Str markdown) {
    auto* parser = CreateMarkdownParser(markdown);
    auto* doc = cmark_parser_finish(parser);
    if (!doc) {
        cmark_parser_free(parser);
        return {};
    }
    Vec<cmark_node*> tags;
    VisitMarkdownNodes(doc, CMARK_NODE_HTML_INLINE, [&](cmark_node* n) { VecAppend(tags, n); });
    for (auto* node : tags) {
        Str tag = CmarkLiteral(node);
        if (str::Eq(tag, StrL("<sup>")) || str::Eq(tag, StrL("</sup>")) || str::Eq(tag, StrL("<sub>")) ||
            str::Eq(tag, StrL("</sub>"))) {
            auto* literal = cmark_node_new(CMARK_NODE_CUSTOM_INLINE);
            if (cmark_node_set_on_enter(literal, CStrTemp(tag)) && cmark_node_insert_before(node, literal)) {
                cmark_node_free(node);
            } else {
                cmark_node_free(literal);
            }
        }
    }
    auto* body = cmark_render_html(doc, CMARK_OPT_DEFAULT, cmark_parser_get_syntax_extensions(parser));
    cmark_node_free(doc);
    cmark_parser_free(parser);
    if (!body) {
        return {};
    }
    str::Builder html;
    html.Append(
        StrL("<!doctype html><html><head><meta charset=\"utf-8\">"
             "<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; img-src 'self'; style-src "
             "'unsafe-inline'\">"
             "<style>"));
    html.Append(MarkdownPageCssTemp());
    html.Append(
        StrL("body {max-width: 68ch; margin: auto; line-height: 1.6; overflow-wrap: anywhere}"
             "pre {white-space: pre-wrap} table {display: block; overflow-x: auto}"));
    html.Append(BrowserTypographyCssTemp(GetWebDocStyle(FileType::Markdown)));
    html.Append(StrL("</style></head><body>"));
    html.Append(Str(body));
    cmark_get_default_mem_allocator()->free(body);
    html.Append(StrL("</body></html>"));
    return html.TakeStr();
}

// Convert Markdown to a full HTML page around the cmark-gfm-rendered body.
Str MarkdownToHtmlPage(Str markdown) {
    // raw HTML is kept; tagfilter and kMarkdownCsp keep it from running script
    int options = CMARK_OPT_DEFAULT | CMARK_OPT_UNSAFE;
    WebDocStyle style = GetWebDocStyle(FileType::Markdown);
    if (style.preserveLineBreaks) {
        options |= CMARK_OPT_HARDBREAKS;
    }
    char* body = MarkdownToHtmlBody(markdown, options);
    if (!body) {
        return {};
    }

    str::Builder html;
    html.Append(
        StrL("<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
             "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"));
    html.Append(Str(kMarkdownCsp, (int)(sizeof(kMarkdownCsp) - 1)));
    html.Append(StrL("<style>"));
    html.Append(Str(MarkdownPageCssTemp()));
    html.Append(BrowserTypographyCssTemp(style));
    html.Append(StrL("</style>"));
    bool hasMath = BodyHasMath(Str(body));
    if (hasMath) {
        html.Append(Str(kMathStylesheet, (int)(sizeof(kMathStylesheet) - 1)));
    }
    html.Append(StrL("</head><body>"));
    CodeBlockCounts counts = RewriteCodeBlocks(html, Str(body));
    cmark_mem* mem = cmark_get_default_mem_allocator();
    mem->free(body);

    // Mermaid diagrams and code coloring need JS (WebView2). Fixed-page MuPDF path has no scripts.
    if (counts.mermaid > 0) {
        html.Append(Str(kMermaidBootstrap, (int)(sizeof(kMermaidBootstrap) - 1)));
    }
    if (counts.withLang > 0) {
        html.Append(Str(kCodeHighlightScript, (int)(sizeof(kCodeHighlightScript) - 1)));
    }
    if (counts.withLang + counts.plain > 0) {
        html.Append(Str(kCodeRunScript, (int)(sizeof(kCodeRunScript) - 1)));
    }
    if (hasMath) {
        html.Append(Str(kMathScripts, (int)(sizeof(kMathScripts) - 1)));
    }
    html.Append(StrL("</body></html>"));

    return html.TakeStr();
}

bool MarkdownToc_UnitTestHtmlLinks() {
    // GitHub's slug rules: letters lowercased (not only ASCII), '_' survives,
    // punctuation and symbols are dropped, each space becomes its own '-'.
    // Generated register docs link to "#intr_state" and
    // "#adc_intr_ctl--trans_en" (#5883).
    struct {
        Str title;
        Str want;
    } slugs[] = {
        {StrL("INTR_STATE"), StrL("intr_state")},
        {StrL("adc_chn0_filter_ctl"), StrL("adc_chn0_filter_ctl")},
        {StrL("adc_intr_ctl . TRANS_EN"), StrL("adc_intr_ctl--trans_en")},
        {StrL("Hello World! (again)"), StrL("hello-world-again")},
        {StrL("Advanced options / settings"), StrL("advanced-options--settings")},
        {StrL("  padded  "), StrL("padded")},
        {StrL("\t\r\nPadded\t\r\n"), StrL("padded")},
        {StrL("\v hello \f"), StrL("-hello-")},
        {StrL("ÄCAFÉ 😀"), StrL("äcafé-")},
        {StrL("Привет Мир"), StrL("привет-мир")},
        {StrL("Ünïcödé Ärger"), StrL("ünïcödé-ärger")},
        {StrL("STRAẞE Straße"), StrL("straße-straße")},
        {StrL("\xe2\x80\x9cQuoted\xe2\x80\x9d \xe2\x80\x94 Title"), StrL("quoted--title")},
        {StrL("Ω and ΣΟΦΙΑ"), StrL("ω-and-σοφια")},
        {StrL("\xc3X\xa9"), StrL("\xc3x\xa9")},
    };
    for (auto& t : slugs) {
        Str slug = MarkdownHeadingSlug(t.title);
        bool ok = str::Eq(slug, t.want);
        if (!ok) {
            fprintf(stderr, "slug of '%s': got '%s', want '%s'\n", CStrTemp(t.title), CStrTemp(slug), CStrTemp(t.want));
        }
        str::Free(slug);
        if (!ok) {
            return false;
        }
    }

    // headings get an anchor with that slug, so "#intr_state" has a target
    Str headings = StrL("## INTR_STATE\n\ntext\n\n### adc_intr_ctl . TRANS_EN\n\nmore\n");
    char* headingsHtml = MarkdownToHtmlBody(headings);
    if (!headingsHtml) {
        return false;
    }
    Str hh(headingsHtml);
    bool headingAnchorsOk = str::Contains(hh, StrL("<a id=\"intr_state\"></a>")) &&
                            str::Contains(hh, StrL("<a id=\"adc_intr_ctl--trans_en\"></a>"));
    cmark_get_default_mem_allocator()->free(headingsHtml);
    if (!headingAnchorsOk) {
        return false;
    }

    TempStr url = MarkdownLinkToHtmlTemp(StrL("other.md"));
    if (!str::Eq(url, StrL("other.html"))) {
        return false;
    }
    url = MarkdownLinkToHtmlTemp(StrL("sub/page.markdown#heading"));
    if (!str::Eq(url, StrL("sub/page.html#heading"))) {
        return false;
    }
    url = MarkdownLinkToHtmlTemp(StrL("UPPER.MD?x=1#part"));
    if (!str::Eq(url, StrL("UPPER.html?x=1#part"))) {
        return false;
    }
    bool linksOk = len(MarkdownLinkToHtmlTemp(StrL("https://example.com/readme.md"))) == 0 &&
                   len(MarkdownLinkToHtmlTemp(StrL("//example.com/readme.md"))) == 0 &&
                   len(MarkdownLinkToHtmlTemp(StrL("#heading"))) == 0;

    Str markdown = StrL(
        "<a id=\"finding-14\"></a>\n\n"
        "before <a id=\"inline-anchor\"></a> after\n\n"
        "<a id=\"bad\" onclick=\"alert(1)\"></a>\n\n"
        "<script>alert(2)</script>\n");
    char* body = MarkdownToHtmlBody(markdown);
    if (!body) {
        return false;
    }
    Str html(body);
    bool anchorsOk = str::Contains(html, StrL("<a id=\"finding-14\"></a>")) &&
                     str::Contains(html, StrL("<a id=\"inline-anchor\"></a>")) &&
                     !str::Contains(html, StrL("onclick")) && !str::Contains(html, StrL("<script>"));
    cmark_mem* mem = cmark_get_default_mem_allocator();
    mem->free(body);
    return linksOk && anchorsOk;
}

bool MarkdownToc_UnitTestHtmlHeadings() {
    Str html = StrL(
        "<!DOCTYPE html><html><body>\n"
        "<h1 id=\"intro\">Introduction</h1>\n"
        "<p>ignored</p>\n"
        "<h2 id=\"details\">Details &amp; Notes</h2>\n"
        "<h3>No Id Here</h3>\n"
        "<h2 id=\"more\">More <em>emphasis</em></h2>\n"
        "</body></html>");
    Vec<MarkdownHeadingItem> hs;
    ParseHtmlHeadingsData(html, hs);

    struct {
        Str title;
        Str anchor;
        int level;
    } want[] = {
        {StrL("Introduction"), StrL("intro"), 1},
        {StrL("Details & Notes"), StrL("details"), 2}, // &amp; decoded
        {StrL("No Id Here"), StrL(""), 3},             // no id -> empty anchor
        {StrL("More emphasis"), StrL("more"), 2},      // nested inline text kept
    };
    bool ok = (len(hs) == (int)dimof(want));
    for (int i = 0; ok && i < len(hs); i++) {
        MarkdownHeadingItem& h = hs[i];
        Str anchor = h.anchor ? h.anchor : StrL("");
        ok = str::Eq(h.title, want[i].title) && str::Eq(anchor, want[i].anchor) && (h.level == want[i].level);
    }
    for (MarkdownHeadingItem& h : hs) {
        str::Free(h.title);
        str::Free(h.anchor);
    }
    return ok;
}

// ```mermaid fences become <pre class="mermaid">; the page path also injects
// pele.min.js when any were rewritten (#5927). Avoid MarkdownToHtmlPage here
// — it needs a live theme for CSS (not set up in -unit-tests).
bool MarkdownToc_UnitTestMermaid() {
    Str md = StrL("before\n\n```mermaid\nflowchart TD\n    A --> B\n```\n\nafter\n");
    char* body = MarkdownToHtmlBody(md);
    if (!body) {
        return false;
    }
    str::Builder rewritten;
    CodeBlockCounts n = RewriteCodeBlocks(rewritten, Str(body));
    cmark_get_default_mem_allocator()->free(body);
    Str html = ToStr(rewritten);
    bool ok = (n.mermaid == 1) && (n.withLang == 0) && str::Contains(html, StrL("<pre class=\"mermaid\">")) &&
              str::Contains(html, StrL("flowchart TD")) && !str::Contains(html, StrL("language-mermaid"));

    // other language fences keep their class and get a data-lang label (#6433);
    // fences without a language are only counted
    body = MarkdownToHtmlBody(StrL("```js\nnot mermaid\n```\n\n```\nplain\n```\n"));
    if (!body) {
        return false;
    }
    str::Builder plainB;
    CodeBlockCounts nPlain = RewriteCodeBlocks(plainB, Str(body));
    cmark_get_default_mem_allocator()->free(body);
    Str plain = ToStr(plainB);
    ok = ok && (nPlain.mermaid == 0) && (nPlain.withLang == 1) && (nPlain.plain == 1) &&
         str::Contains(plain, StrL("<pre data-lang=\"js\"><code class=\"language-js\">")) &&
         str::Contains(plain, StrL("<pre><code>plain")) && !str::Contains(plain, StrL("pre class=\"mermaid\""));
    Str run = MermaidRunJs();
    ok = ok && str::Contains(run, StrL("pele.mount"));
    return ok;
}

// $TeX$, $$TeX$$ and $`TeX`$ reach the page verbatim, for temml to typeset
// (#6614): markdown escapes and emphasis don't apply inside, prices stay text.
bool MarkdownToc_UnitTestMath() {
    struct {
        Str md;
        Str want;
    } cases[] = {
        {StrL("Inline $\\int_0^\\infty x \\, dx$ here.\n"),
         StrL("<p>Inline <span class=\"math math-inline\">\\int_0^\\infty x \\, dx</span> here.</p>\n")},
        {StrL("$$\\left( \\sum_{k=1}^n a_k b_k \\right)^2 \\leq \\sum_{k=1}^n a_k^2$$\n"),
         StrL("<p><span class=\"math math-display\">\\left( \\sum_{k=1}^n a_k b_k \\right)^2 \\leq \\sum_{k=1}^n "
              "a_k^2</span></p>\n")},
        {StrL("$$\n\\begin{aligned}\na &= b \\\\\nc &< d\n\\end{aligned}\n$$\n"),
         StrL("<p><span class=\"math math-display\">\n\\begin{aligned}\na &amp;= b \\\\\nc &amp;&lt; "
              "d\n\\end{aligned}\n</span></p>\n")},
        {StrL("GitHub $`\\sqrt{2}`$ form\n"),
         StrL("<p>GitHub <span class=\"math math-inline\">\\sqrt{2}</span> form</p>\n")},
        {StrL("*a $x*y$ b*\n"), StrL("<p><em>a <span class=\"math math-inline\">x*y</span> b</em></p>\n")},
        {StrL("$a \\$ b$\n"), StrL("<p><span class=\"math math-inline\">a \\$ b</span></p>\n")},
        {StrL("Prices $5 and $10.\n"), StrL("<p>Prices $5 and $10.</p>\n")},
        {StrL("From $20 to $30 each\n"), StrL("<p>From $20 to $30 each</p>\n")},
        {StrL("$ x$ and $x $\n"), StrL("<p>$ x$ and $x $</p>\n")},
        {StrL("Escaped \\$x\\$\n"), StrL("<p>Escaped $x$</p>\n")},
        {StrL("Empty $$ $$ and $``$\n"), StrL("<p>Empty $$ $$ and $``$</p>\n")},
        {StrL("`$x$` code\n"), StrL("<p><code>$x$</code> code</p>\n")},
        {StrL("Unclosed $x\n"), StrL("<p>Unclosed $x</p>\n")},
        // LaTeX's own delimiters and display environments
        {StrL("With \\(f(x) + \\frac{1}{2}\\) in text.\n"),
         StrL("<p>With <span class=\"math math-inline\">f(x) + \\frac{1}{2}</span> in text.</p>\n")},
        {StrL("Inline \\( a_b \\) after an escape.\n"),
         StrL("<p>Inline <span class=\"math math-inline\"> a_b </span> after an escape.</p>\n")},
        {StrL("\\[\na &= b \\\\[2pt]\nc &< d\n\\]\n"),
         StrL("<p><span class=\"math math-display\">\na &amp;= b \\\\[2pt]\nc &amp;&lt; d\n</span></p>\n")},
        {StrL("\\begin{equation}\n\\begin{aligned}\nx &= 1 \\\\\ny &= 2\n\\end{aligned}\n\\end{equation}\n"),
         StrL("<p><span class=\"math math-display\">\\begin{equation}\n\\begin{aligned}\nx &amp;= 1 \\\\\ny &amp;= 2\n"
              "\\end{aligned}\n\\end{equation}</span></p>\n")},
        {StrL("\\begin{align*}a&=b\\end{align*}\n"),
         StrL("<p><span class=\"math math-display\">\\begin{align*}a&amp;=b\\end{align*}</span></p>\n")},
        {StrL("> Use \\(x_1\\) here.\n"),
         StrL("<blockquote>\n<p>Use <span class=\"math math-inline\">x_1</span> here.</p>\n</blockquote>\n")},
        {StrL("\\\\(x\\\\) stays literal.\n"), StrL("<p>\\(x\\) stays literal.</p>\n")},
        {StrL("Code `\\(x_1\\)` and escaped \\[ bracket.\n"),
         StrL("<p>Code <code>\\(x_1\\)</code> and escaped [ bracket.</p>\n")},
        {StrL("Empty \\( \\) and unmatched \\begin{equation}\n"),
         StrL("<p>Empty ( ) and unmatched \\begin{equation}</p>\n")},
    };
    for (auto& c : cases) {
        char* body = MarkdownToHtmlBody(c.md, CMARK_OPT_UNSAFE);
        if (!body) {
            return false;
        }
        bool ok = str::Eq(Str(body), c.want);
        if (!ok) {
            fprintf(stderr, "math\n md: %s got: %s want: %s\n", c.md.s, body, c.want.s);
        }
        cmark_get_default_mem_allocator()->free(body);
        if (!ok) {
            return false;
        }
    }

    // ```math is display math; the page loads temml only when there is math
    char* body = MarkdownToHtmlBody(StrL("```math\nx < \\frac{1}{2}\n```\n"));
    if (!body) {
        return false;
    }
    bool fenceHasMath = BodyHasMath(Str(body));
    str::Builder rewritten;
    CodeBlockCounts n = RewriteCodeBlocks(rewritten, Str(body));
    cmark_get_default_mem_allocator()->free(body);
    Str html = ToStr(rewritten);
    bool ok = fenceHasMath && n.math == 1 && n.withLang == 0 &&
              str::Contains(html, StrL("<div class=\"math math-display\">x &lt; \\frac{1}{2}\n</div>")) &&
              !str::Contains(html, StrL("language-math"));
    if (!ok) {
        fprintf(stderr, "math fence: %s\n", html.s);
        return false;
    }

    body = MarkdownToHtmlBody(StrL("No math, $5 only.\n"));
    if (!body) {
        return false;
    }
    ok = !BodyHasMath(Str(body));
    cmark_get_default_mem_allocator()->free(body);

    // a heading's TeX is part of its anchor, as text
    body = MarkdownToHtmlBody(StrL("## Area $\\pi r^2$\n"), CMARK_OPT_UNSAFE);
    if (!body) {
        return false;
    }
    bool headOk = str::Contains(Str(body), StrL("id=\"area-pi-r2\""));
    if (!headOk) {
        fprintf(stderr, "math heading: %s\n", body);
    }
    cmark_get_default_mem_allocator()->free(body);
    return ok && headOk && str::Contains(MathRunJs(), StrL("temml.render"));
}

struct ConcurrentParseCtx {
    int iterations = 0;
    AtomicInt failures;
};

static const Str kConcurrentMd = StrL("~~gone~~ $x^2$ ==marked== *em*\n");
static const Str kConcurrentHtml =
    StrL("<p><del>gone</del> <span class=\"math math-inline\">x^2</span> <mark>marked</mark> <em>em</em></p>\n");

static void ConcurrentParseWorker(ConcurrentParseCtx* ctx) {
    for (int i = 0; i < ctx->iterations; i++) {
        char* body = MarkdownToHtmlBody(kConcurrentMd);
        if (!body || !str::Eq(Str(body), kConcurrentHtml)) {
            AtomicIntInc(&ctx->failures);
        }
        cmark_get_default_mem_allocator()->free(body);
    }
}

// Extensions' inline characters (~ $ =) were in process-wide tables that each
// parse set and, when done, cleared, so a parse on another thread could lose
// them mid-way and render ~~x~~ as text (ParseMarkdownTocsParallel parses
// files on several threads).
bool MarkdownToc_UnitTestConcurrentParse() {
    EnsureCmarkPluginsRegistered();
    ConcurrentParseCtx ctx;
    ctx.iterations = 2000;
    AtomicIntSet(&ctx.failures, 0);
    Vec<ThreadHandle> threads;
    for (int t = 0; t < 4; t++) {
        VecAppend(threads, StartThread(MkFunc0(ConcurrentParseWorker, &ctx), StrL("MdParseTest")));
    }
    for (ThreadHandle& h : threads) {
        JoinThread(&h, -1);
    }
    int failures = AtomicIntGet(&ctx.failures);
    if (failures > 0) {
        fprintf(stderr, "concurrent markdown parse: %d of %d wrong\n", failures, 4 * ctx.iterations);
    }
    return failures == 0;
}

bool MarkdownToc_UnitTestHighlightWikilinks() {
    struct {
        Str md;
        Str want;
    } cases[] = {
        {StrL("==hi==\n"), StrL("<p><mark>hi</mark></p>\n")},
        {StrL("==**bold**==\n"), StrL("<p><mark><strong>bold</strong></mark></p>\n")},
        {StrL("== highlighted ==\n"), StrL("<p><mark> highlighted </mark></p>\n")},
        {StrL("`==no==`\n"), StrL("<p><code>==no==</code></p>\n")},
        {StrL("[[Page]]\n"), StrL("<p><a href=\"Page.html\">Page</a></p>\n")},
        {StrL("[[folder/Page]]\n"), StrL("<p><a href=\"folder/Page.html\">Page</a></p>\n")},
        {StrL("[[Page.md]]\n"), StrL("<p><a href=\"Page.html\">Page</a></p>\n")},
        {StrL("[[./Page]]\n"), StrL("<p><a href=\"Page.html\">Page</a></p>\n")},
        {StrL("[[My Page]]\n"), StrL("<p><a href=\"My%20Page.html\">My Page</a></p>\n")},
        {StrL("[[Page#Hello World]]\n"), StrL("<p><a href=\"Page.html#hello-world\">Page</a></p>\n")},
        {StrL("[[#Hello World]]\n"), StrL("<p><a href=\"#hello-world\">Hello World</a></p>\n")},
        {StrL("[[Page|the alias]]\n"), StrL("<p><a href=\"Page.html\">the alias</a></p>\n")},
        {StrL("![[Page]]\n"), StrL("<p>![[Page]]</p>\n")},
        {StrL("[[../Page]]\n"), StrL("<p>[[../Page]]</p>\n")},
        {StrL("[[Photo.png]]\n"), StrL("<p>[[Photo.png]]</p>\n")},
        {StrL("==[[Page]]==\n"), StrL("<p><mark><a href=\"Page.html\">Page</a></mark></p>\n")},
    };
    for (auto& c : cases) {
        char* body = MarkdownToHtmlBody(c.md, CMARK_OPT_UNSAFE);
        if (!body) {
            return false;
        }
        bool ok = str::Eq(Str(body), c.want);
        if (!ok) {
            fprintf(stderr, "highlight/wikilink\n md: %s got: %s want: %s\n", c.md.s, body, c.want.s);
        }
        cmark_get_default_mem_allocator()->free(body);
        if (!ok) {
            return false;
        }
    }

    char* fenced = MarkdownToHtmlBody(StrL("```\n==no==\n[[Page]]\n```\n"), CMARK_OPT_UNSAFE);
    if (!fenced) {
        return false;
    }
    Str fence(fenced);
    bool fenceOk = str::Contains(fence, StrL("==no==")) && str::Contains(fence, StrL("[[Page]]")) &&
                   !str::Contains(fence, StrL("<mark>")) && !str::Contains(fence, StrL("href="));
    cmark_get_default_mem_allocator()->free(fenced);
    if (!fenceOk) {
        return false;
    }

    char* headed = MarkdownToHtmlBody(StrL("See [[#Hello World]]\n\n## Hello World\n\n> ## Quoted\n\n- ## Listed\n"),
                                      CMARK_OPT_UNSAFE);
    if (!headed) {
        return false;
    }
    Str head(headed);
    bool headOk = str::Contains(head, StrL("href=\"#hello-world\"")) &&
                  str::Contains(head, StrL("id=\"hello-world\"")) && str::Contains(head, StrL("id=\"quoted\"")) &&
                  str::Contains(head, StrL("id=\"listed\""));
    cmark_get_default_mem_allocator()->free(headed);
    return headOk;
}

bool MarkdownToc_TestLineBreaks() {
    Str markdown = StrL(
        "soft\nline\n\nhard  \nline\n\nslash\\\nline\n\n"
        "`inline\ncode`\n\n```text\ncode\nline\n```\n");
    Str tail = StrL(
        "<p>hard<br />\nline</p>\n<p>slash<br />\nline</p>\n"
        "<p><code>inline code</code></p>\n"
        "<pre><code class=\"language-text\">code\nline\n</code></pre>\n");
    struct {
        int options;
        Str firstParagraph;
    } cases[] = {{CMARK_OPT_DEFAULT, StrL("<p>soft\nline</p>\n")},
                 {CMARK_OPT_HARDBREAKS, StrL("<p>soft<br />\nline</p>\n")}};
    for (auto& c : cases) {
        char* body = MarkdownToHtmlBody(markdown, c.options);
        if (!body) {
            return false;
        }
        Str expected = str::JoinTemp(c.firstParagraph, tail);
        bool ok = str::Eq(Str(body), expected);
        cmark_get_default_mem_allocator()->free(body);
        if (!ok) {
            return false;
        }
    }
    return true;
}

#if defined(SUMATRA_NG)
// --- Markdown for gpui's TextView --------------------------------------------

// How many of `c` are at `at`.
static int RunLen(Str s, int at, char c) {
    int n = at;
    while (n < len(s) && s.s[n] == c) {
        n++;
    }
    return n - at;
}

// the end of the code span that the backticks at `at` open, or -1
static int CodeSpanEnd(Str s, int at) {
    int n = RunLen(s, at, '`');
    for (int i = at + n; i < len(s);) {
        int m = RunLen(s, i, '`');
        if (m == n) {
            return i + m;
        }
        i += m > 0 ? m : 1;
    }
    return -1;
}

// the closing "==" of a highlight opened at `at`, or -1
static int HighlightEnd(Str s, int at) {
    if (RunLen(s, at, '=') != 2) {
        return -1;
    }
    for (int i = at + 2; i < len(s);) {
        if (s.s[i] == '\\') {
            i += 2;
            continue;
        }
        if (s.s[i] == '`') {
            int end = CodeSpanEnd(s, i);
            i = end > 0 ? end : i + RunLen(s, i, '`');
            continue;
        }
        int n = RunLen(s, i, '=');
        if (n == 2 && i > at + 2) {
            return i;
        }
        i += n > 0 ? n : 1;
    }
    return -1;
}

static void AppendInlineForTextView(str::Builder& out, Str s) {
    for (int i = 0; i < len(s);) {
        char c = s.s[i];
        if (c == '\\' && i + 1 < len(s)) {
            out.Append(Str(s.s + i, 2));
            i += 2;
            continue;
        }
        if (c == '`') {
            int end = CodeSpanEnd(s, i);
            end = end > 0 ? end : i + RunLen(s, i, '`');
            out.Append(Str(s.s + i, end - i));
            i = end;
            continue;
        }
        if (c == '=') {
            int end = HighlightEnd(s, i);
            if (end > 0) {
                out.Append(StrL("<mark>"));
                AppendInlineForTextView(out, Str(s.s + i + 2, end - i - 2));
                out.Append(StrL("</mark>"));
                i = end + 2;
                continue;
            }
            int n = RunLen(s, i, '=');
            out.Append(Str(s.s + i, n));
            i += n;
            continue;
        }
        Str rest(s.s + i, len(s) - i);
        int close = str::StartsWith(rest, StrL("[[")) ? str::IndexOf(rest, StrL("]]")) : -1;
        bool isEmbed = i > 0 && s.s[i - 1] == '!';
        if (close > 0 && !isEmbed) {
            str::Builder url;
            str::Builder label;
            if (FillWikilink(Str(rest.s + 2, close - 2), url, label)) {
                out.Append(fmt("[%s](<%s>)", ToStr(label), ToStr(url)));
                i += close + 2;
                continue;
            }
        }
        out.AppendChar(c);
        i++;
    }
}

static int LineIndent(Str line) {
    int n = 0;
    for (int i = 0; i < len(line); i++) {
        if (line.s[i] == '\t') {
            n += 4;
        } else if (line.s[i] == ' ') {
            n++;
        } else {
            break;
        }
    }
    return n;
}

static bool IsListItem(Str line) {
    str::TrimWsBoth(line);
    if (len(line) < 2) {
        return false;
    }
    char c = line.s[0];
    if (c == '-' || c == '*' || c == '+') {
        return line.s[1] == ' ';
    }
    int n = 0;
    while (n < len(line) && str::IsDigit(line.s[n])) {
        n++;
    }
    return n > 0 && n < len(line) && (line.s[n] == '.' || line.s[n] == ')');
}

// What orig's MarkdownToHtmlBody() does on top of GitHub's Markdown, done to
// the source, because gpui parses that itself: [[wiki links]], ==highlight==
// and, with hardBreaks, a break at every line end. Code stays as it is.
Str MarkdownForTextView(Str md, bool hardBreaks) {
    str::TrimPrefix(md, StrL("\xEF\xBB\xBF"));
    str::Builder out;
    str::Builder para; // the lines of a paragraph: inline syntax spans them
    auto flush = [&] {
        AppendInlineForTextView(out, ToStr(para));
        para.Reset();
    };
    char fence = 0;
    int fenceLen = 0;
    bool prevBlank = true;
    bool inList = false;
    Str rest = md;
    while (len(rest) > 0) {
        int nl = str::IndexOfChar(rest, '\n');
        Str full(rest.s, nl >= 0 ? nl + 1 : len(rest));
        rest = Str(rest.s + len(full), len(rest) - len(full));
        Str line = full;
        while (len(line) > 0 && str::IsWs(line.s[len(line) - 1])) {
            line.len--;
        }
        Str text = line;
        // a fence can be in a quote or a list
        while (len(text) > 0 && (text.s[0] == ' ' || text.s[0] == '>' || text.s[0] == '\t')) {
            text = Str(text.s + 1, len(text) - 1);
        }
        char c = len(text) > 0 ? text.s[0] : 0;
        int n = c == '`' || c == '~' ? RunLen(text, 0, c) : 0;
        if (fence) {
            out.Append(full);
            if (c == fence && n >= fenceLen && n == len(text)) {
                fence = 0;
            }
            continue;
        }
        if (n >= 3 && !(c == '`' && str::ContainsChar(Str(text.s + n, len(text) - n), '`'))) {
            flush();
            out.Append(full);
            fence = c;
            fenceLen = n;
            prevBlank = false;
            continue;
        }
        bool blank = len(text) == 0;
        if (IsListItem(line)) {
            inList = true;
        } else if (!blank && prevBlank && LineIndent(line) == 0) {
            inList = false;
        }
        bool isCode = !blank && prevBlank && !inList && LineIndent(line) >= 4;
        if (blank || isCode) {
            flush();
            out.Append(full);
            // the next line of an indented block is one as well
            prevBlank = true;
            continue;
        }
        prevBlank = false;
        bool nextBlank = len(rest) == 0 || rest.s[0] == '\n' || rest.s[0] == '\r';
        if (hardBreaks && !nextBlank && nl >= 0) {
            para.Append(line);
            para.Append(StrL("  \n"));
        } else {
            para.Append(full);
        }
    }
    flush();
    return out.TakeStr();
}

// the id orig gives a heading and links point at; caller frees
Str MarkdownHeadingId(Str title) {
    return MarkdownHeadingSlug(title);
}

// "Page.md#x" as the url of the page the models serve; empty for other links
TempStr MarkdownPageLinkTemp(Str url) {
    return MarkdownLinkToHtmlTemp(url);
}

bool MarkdownToc_UnitTestTextView() {
    struct {
        Str md;
        Str want;
        bool hardBreaks = false;
    } cases[] = {
        {StrL("==hi==\n"), StrL("<mark>hi</mark>\n")},
        {StrL("==**bold**== a == b\n"), StrL("<mark>**bold**</mark> a == b\n")},
        {StrL("`==no==` ===x=== \\==y==\n"), StrL("`==no==` ===x=== \\==y==\n")},
        {StrL("[[Page]] and [[folder/Page]]\n"), StrL("[Page](<Page.md>) and [Page](<folder/Page.md>)\n")},
        {StrL("[[My Page#Hello World|the alias]]\n"), StrL("[the alias](<My Page.md#hello-world>)\n")},
        {StrL("==[[Page]]==\n"), StrL("<mark>[Page](<Page.md>)</mark>\n")},
        {StrL("![[Page]] [[../Page]] [[Photo.png]]\n"), StrL("![[Page]] [[../Page]] [[Photo.png]]\n")},
        {StrL("```\n==no==\n[[Page]]\n```\n==yes==\n"), StrL("```\n==no==\n[[Page]]\n```\n<mark>yes</mark>\n")},
        {StrL("> ~~~\n> ==no==\n> ~~~\n"), StrL("> ~~~\n> ==no==\n> ~~~\n")},
        {StrL("a\n\n    ==no==\n    ==no==\n\n- b\n\n    ==yes==\n"),
         StrL("a\n\n    ==no==\n    ==no==\n\n- b\n\n    <mark>yes</mark>\n")},
        {StrL("==two\nlines== `co\nde ==no==`\n"), StrL("<mark>two\nlines</mark> `co\nde ==no==`\n")},
        {StrL("\xEF\xBB\xBF# T\n"), StrL("# T\n")},
        {StrL("soft\r\nline\n\nnext\n"), StrL("soft  \nline\n\nnext\n"), true},
        {StrL("soft\nline\n"), StrL("soft\nline\n")},
    };
    for (auto& c : cases) {
        Str got = MarkdownForTextView(c.md, c.hardBreaks);
        bool ok = str::Eq(got, c.want);
        if (!ok) {
            fprintf(stderr, "markdown for TextView\n md: %s got: %s want: %s\n", c.md.s, got.s, c.want.s);
        }
        str::Free(got);
        if (!ok) {
            return false;
        }
    }
    return true;
}
#endif
