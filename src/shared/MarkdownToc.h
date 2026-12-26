/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#define SUMATRA_MARKDOWN_HOST "https://sumatrapdf.markdown/"
#define SUMATRA_MARKDOWN_PELE "pele.min.js"
#define SUMATRA_MARKDOWN_MERMAID "mermaid-run.js"
#define SUMATRA_MARKDOWN_HIGHLIGHT "microlighter.min.js"
#define SUMATRA_MARKDOWN_CODE "code-run.js"
#define SUMATRA_MARKDOWN_TEMML "temml.min.js"
#define SUMATRA_MARKDOWN_TEMML_CSS "temml.css"
#define SUMATRA_MARKDOWN_MATH "math-run.js"

struct MarkdownHeadingItem {
    Str title;
    Str anchor;
    int level = 0;
};

struct MarkdownFileToc {
    Str filePath;
    Vec<MarkdownHeadingItem>* headings; // owned; a pointer so Vec<MarkdownFileToc> stays memcpy-safe
};

// htmlMode collects/parses sibling .html/.htm files instead of .md/.markdown
void CollectMarkdownFiles(Str baseDir, Str openedFile, bool htmlMode, StrVec& filesOut);

void ParseMarkdownTocsParallel(StrVec& files, bool htmlMode, Vec<MarkdownFileToc>& tocsOut);

Str MarkdownToHtmlPage(Str markdown);
Str ReadModeHtmlPage(Str markdown);
// what a Markdown page is drawn with: black on white, or the document colors
struct MarkdownColors {
    Color bg = 0;
    Color fg = 0;
    Color link = 0;
    Color muted = 0;
    Color border = 0;
    Color codeBg = 0;
    Color mark = 0;
    Color markFg = 0;
};
MarkdownColors GetMarkdownColors();
#if defined(SUMATRA_NG)
Str MarkdownForTextView(Str md, bool hardBreaks);
Str MarkdownHeadingId(Str title);
TempStr MarkdownPageLinkTemp(Str url);
#endif
struct WebDocStyle;
TempStr BrowserTypographyCssTemp(const WebDocStyle&);
Str MermaidRunJs();
Str CodeRunJs();
Str MathRunJs();
