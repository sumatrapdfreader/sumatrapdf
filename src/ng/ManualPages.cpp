/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"

#include "EmbeddedResources.h"
#include "ManualPages.h"
#include "Translations.h"

constexpr const char* kImagesUrl = "https://files.sumatrapdfreader.org/assets/sumatrapdf/docs/img/";
constexpr const char* kScriptsUrl = "https://www.sumatrapdfreader.org/docs/scripts/";
constexpr const char* kDiscussionUrl = "https://github.com/sumatrapdfreader/sumatrapdf/discussions/";

// --- the embedded files ------------------------------------------------------

// unpacked once each and kept
struct ManualFile {
    ManualFile* next;
    Str name;
    Str data;
};

static ManualFile* gFiles = nullptr;

static Str FileData(Str name) {
    for (ManualFile* f = gFiles; f; f = f->next) {
        if (str::Eq(f->name, name)) {
            return f->data;
        }
    }
    int size = 0;
    u8* data = GetEmbeddedFileData(name, &size);
    auto* f = AllocStruct<ManualFile>();
    f->name = str::Dup(name);
    f->data = Str((char*)data, size);
    f->next = gFiles;
    gFiles = f;
    return f->data;
}

static Str WithoutExt(Str page) {
    int dot = str::LastIndexOfChar(page, '.');
    return dot >= 0 ? Str(page.s, dot) : page;
}

static bool IsScriptPage(Str page) {
    return str::StartsWith(page, StrL("scripts/"));
}

static Str PageSource(Str page) {
    return IsScriptPage(page) ? FileData(page) : FileData(str::JoinTemp(WithoutExt(page), StrL(".md")));
}

// the next line without its line end; false at the end
static bool NextLine(Str& rest, Str& line) {
    if (len(rest) == 0) {
        return false;
    }
    int nl = str::IndexOfChar(rest, '\n');
    int n = nl >= 0 ? nl + 1 : len(rest);
    line = Str(rest.s, n);
    rest = Str(rest.s + n, len(rest) - n);
    // not str::TrimSuffixWhitespace(): it writes to the text
    while (len(line) > 0 && str::IsWs(line.s[len(line) - 1])) {
        line.len--;
    }
    return true;
}

static Str Trimmed(Str s) {
    str::TrimWsBoth(s);
    return s;
}

// "[title](url)" at the start of s; `after` is what follows it
static bool ParseLink(Str s, Str& title, Str& url, Str& after) {
    if (!str::StartsWith(s, StrL("["))) {
        return false;
    }
    int mid = str::IndexOf(s, StrL("]("));
    if (mid < 0) {
        return false;
    }
    Str rest = Str(s.s + mid + 2, len(s) - mid - 2);
    int end = str::IndexOfChar(rest, ')');
    if (end < 0) {
        return false;
    }
    title = Str(s.s + 1, mid - 1);
    url = Str(rest.s, end);
    after = Str(rest.s + end + 1, len(rest) - end - 1);
    return true;
}

// --- tables of commands ------------------------------------------------------

constexpr int kCommandCols = 4; // ids, shortcuts, palette, notes

static void ParseCsvLine(Str line, str::Builder* cols) {
    int col = 0;
    bool quoted = false;
    for (int i = 0; i < len(line); i++) {
        char c = line.s[i];
        if (c == '"') {
            if (quoted && i + 1 < len(line) && line.s[i + 1] == '"') {
                cols[col].AppendChar('"');
                i++;
            } else {
                quoted = !quoted;
            }
        } else if (c == ',' && !quoted && col + 1 < kCommandCols) {
            col++;
        } else {
            cols[col].AppendChar(c);
        }
    }
}

static void AppendCell(str::Builder& out, Str s) {
    for (int i = 0; i < len(s); i++) {
        if (s.s[i] == '|') {
            out.AppendChar('\\');
        }
        out.AppendChar(s.s[i]);
    }
}

static void AppendCodeCell(str::Builder& out, Str s) {
    if (len(s) == 0) {
        return;
    }
    // a code span with a ` in it needs longer marks
    bool hasTick = str::ContainsChar(s, '`');
    out.Append(hasTick ? StrL("`` ") : StrL("`"));
    AppendCell(out, s);
    out.Append(hasTick ? StrL(" ``") : StrL("`"));
}

// Split() makes one empty word of an empty string
static void SplitWords(StrVec& out, Str s) {
    str::TrimWsBoth(s);
    if (len(s) > 0) {
        Split(&out, s, StrL(" "), true);
    }
}

static bool HasAllWords(Str s, const StrVec& words) {
    for (Str w : words) {
        if (!str::ContainsI(s, w)) {
            return false;
        }
    }
    return true;
}

// csv is the body of a ```commands fence; false when no row is left
static bool AppendCommands(str::Builder& out, Str csv, const StrVec& words) {
    Str line;
    bool isHeader = true;
    int nRows = 0;
    while (NextLine(csv, line)) {
        if (len(line) == 0) {
            continue;
        }
        if (!isHeader && !HasAllWords(line, words)) {
            continue;
        }
        str::Builder cols[kCommandCols];
        ParseCsvLine(line, cols);
        Str ids = Trimmed(ToStr(cols[0]));
        Str keys = Trimmed(ToStr(cols[1]));
        Str name = Trimmed(ToStr(cols[2]));
        Str notes = Trimmed(ToStr(cols[3]));
        if (isHeader) {
            out.Append(fmt("| %s | %s | %s |\n|---|---|---|\n", ids, keys, name));
            isHeader = false;
            continue;
        }
        out.Append(StrL("| "));
        AppendCodeCell(out, ids);
        out.Append(StrL(" | "));
        AppendCodeCell(out, keys);
        out.Append(StrL(" | "));
        AppendCell(out, name);
        if (len(notes) > 0) {
            out.Append(len(name) > 0 ? StrL(" \xE2\x80\x93 ") : Str());
            AppendCell(out, notes);
        }
        out.Append(StrL(" |\n"));
        nRows++;
    }
    out.AppendChar('\n');
    return nRows > 0;
}

// --- diagrams ----------------------------------------------------------------

// the sv-* classes of docs/sumatra.css as attributes: gpui reads no style sheet
struct DiagramClass {
    const char* name;
    const char* attrs;
    const char* darkAttrs;
};

static const DiagramClass gDiagramClasses[] = {
    {"sv-win", "fill=\"#e2e2e2\" stroke=\"#8c8c8c\" stroke-width=\"1.5\"",
     "fill=\"#2c2c2c\" stroke=\"#707070\" stroke-width=\"1.5\""},
    {"sv-bar", "fill=\"#cfcfcf\"", "fill=\"#3c3c3c\""},
    {"sv-pg", "fill=\"#ffffff\" stroke=\"#7d7d7d\" stroke-width=\"1\"",
     "fill=\"#e6e6e6\" stroke=\"#a0a0a0\" stroke-width=\"1\""},
    {"sv-off", "fill=\"none\" stroke=\"#a5a5a5\" stroke-width=\"1\" stroke-dasharray=\"4 3\"",
     "fill=\"none\" stroke=\"#626262\" stroke-width=\"1\" stroke-dasharray=\"4 3\""},
    {"sv-nb", "fill=\"#ffffff\"", "fill=\"#e6e6e6\""},
    {"sv-ln", "stroke=\"#c4c4c4\" stroke-width=\"2\" stroke-linecap=\"round\"",
     "stroke=\"#b4b4b4\" stroke-width=\"2\" stroke-linecap=\"round\""},
    {"sv-n", "fill=\"#5c5c5c\" font-size=\"14\" font-weight=\"600\" text-anchor=\"middle\"",
     "fill=\"#4a4a4a\" font-size=\"14\" font-weight=\"600\" text-anchor=\"middle\""},
    {"sv-noff", "fill=\"#a5a5a5\" font-size=\"14\" font-weight=\"600\" text-anchor=\"middle\"",
     "fill=\"#626262\" font-size=\"14\" font-weight=\"600\" text-anchor=\"middle\""},
    {"sv-lb", "fill=\"#232323\" font-size=\"13\" text-anchor=\"middle\"",
     "fill=\"#e8e8e6\" font-size=\"13\" text-anchor=\"middle\""},
    {"sv-ac", "fill=\"none\" stroke=\"#2b6cd4\" stroke-width=\"1.5\"",
     "fill=\"none\" stroke=\"#73a7ff\" stroke-width=\"1.5\""},
    {"sv-acf", "fill=\"#2b6cd4\"", "fill=\"#73a7ff\""},
    {"sv-act", "fill=\"#2b6cd4\" font-size=\"12\" text-anchor=\"middle\"",
     "fill=\"#73a7ff\" font-size=\"12\" text-anchor=\"middle\""},
};

static Str DiagramWithColors(Str svg, bool dark) {
    str::Builder out;
    Str cls = StrL("class=\"");
    for (;;) {
        int at = str::IndexOf(svg, cls);
        if (at < 0) {
            break;
        }
        Str value = Str(svg.s + at + len(cls), len(svg) - at - len(cls));
        int end = str::IndexOfChar(value, '"');
        if (end < 0) {
            break;
        }
        out.Append(Str(svg.s, at));
        Str name = Str(value.s, end);
        for (const DiagramClass& c : gDiagramClasses) {
            if (str::Eq(name, Str(c.name))) {
                out.Append(Str(dark ? c.darkAttrs : c.attrs));
                break;
            }
        }
        svg = Str(value.s + end + 1, len(value) - end - 1);
    }
    out.Append(svg);
    return out.TakeStr();
}

// the body of the idx-th ```svg fence
static Str FindDiagram(Str md, int idx) {
    Str line;
    while (NextLine(md, line)) {
        if (!str::Eq(line, StrL("```svg"))) {
            continue;
        }
        char* start = md.s;
        char* end = start;
        while (NextLine(md, line) && !str::Eq(line, StrL("```"))) {
            end = md.s;
        }
        if (idx-- == 0) {
            return Str(start, (int)(end - start));
        }
    }
    return {};
}

// "diagram/<page>/<light|dark>/<n>.svg"
Str ManualPagePicture(Str path) {
    StrVec parts;
    Split(&parts, path, StrL("/"));
    if (len(parts) != 4 || !str::Eq(parts.At(0), StrL("diagram"))) {
        return {};
    }
    Str svg = FindDiagram(FileData(str::JoinTemp(parts.At(1), StrL(".md"))), ParseInt(parts.At(3)));
    return len(svg) > 0 ? DiagramWithColors(svg, str::Eq(parts.At(2), StrL("dark"))) : Str();
}

// --- questions for an AI -----------------------------------------------------

static const struct {
    const char* name;
    const char* url;
} gAIs[kManualAICount] = {
    {"Grok", "https://grok.com/?q="},
    {"ChatGPT", "https://chatgpt.com/?q="},
    {"Claude", "https://claude.ai/new?q="},
    {"Perplexity", "https://www.perplexity.ai/search?q="},
    {"Copilot", "https://www.bing.com/copilotsearch?q="},
};

Str ManualAIName(int ai) {
    return Str(gAIs[ai].name);
}

TempStr ManualAskUrlTemp(int ai, Str question) {
    Str about = StrL(
        "This is a question about SumatraPDF application "
        "(https://www.sumatrapdfreader.org/docs/SumatraPDF-all-docs-for-llm-ai.md). Question: ");
    return str::JoinTemp(Str(gAIs[ai].url), url::EncodeTemp(str::JoinTemp(about, question)));
}

static void AppendAskForScript(str::Builder& out) {
    Str request = StrL(
        "Write SumatraPDF ecma5 javascript script. API reference: "
        "https://www.sumatrapdfreader.org/docs/Tool-run-javascript-reference.md Example scripts: "
        "https://www.sumatrapdfreader.org/docs/all-scripts-7f9e.js\n"
        "Add one '// Arg: initial value : description' comment for each argument, in scriptArgs order, as in the "
        "examples.\nWrite me a script that converts all pages to PNG images.");
    out.Append(StrL("Ask an AI to write a script, for example one that converts all pages to PNG images:"));
    for (int i = 0; i < kManualAICount; i++) {
        out.Append(fmt("%s[%s](<%s%s>)", i > 0 ? StrL(" \xE2\x80\xA2 ") : StrL(" "), Str(gAIs[i].name),
                       Str(gAIs[i].url), url::EncodeTemp(request)));
    }
    out.Append(StrL("\n"));
}

// --- pages -------------------------------------------------------------------

// "- [Title](Page.md) <youtube link> <mp4 link>" of Features.md
static bool AppendFeature(str::Builder& out, Str line) {
    Str title, url, after;
    if (!str::StartsWith(line, StrL("- ")) || !ParseLink(Str(line.s + 2, len(line) - 2), title, url, after)) {
        return false;
    }
    after = Trimmed(after);
    if (!str::StartsWith(after, StrL("https://"))) {
        return false;
    }
    int space = str::IndexOfChar(after, ' ');
    Str video = space > 0 ? Str(after.s, space) : after;
    out.Append(fmt("- [%s](%s) \xE2\x80\x93 [video](%s)\n", title, url, video));
    return true;
}

static void AppendScriptPage(str::Builder& out, Str name, Str source) {
    str::Builder args;
    str::Builder from;
    bool isFromDiscussion = str::StartsWith(name, StrL("discussion-"));
    Str rest = source;
    Str line;
    while (NextLine(rest, line)) {
        line = Trimmed(line);
        if (str::TrimPrefix(line, StrL("// Info:"))) {
            out.Append(fmt("%s\n\n", Trimmed(line)));
        } else if (str::TrimPrefix(line, StrL("// Arg:"))) {
            Str value, hint;
            if (!str::Cut(line, StrL(" : "), &value, &hint)) {
                value = {};
                hint = line;
            }
            args.Append(fmt("1. %s", Trimmed(hint)));
            if (len(Trimmed(value)) > 0) {
                args.Append(fmt(" (default: `%s`)", Trimmed(value)));
            }
            args.AppendChar('\n');
        } else if (str::TrimPrefix(line, StrL("// Discussion #"))) {
            int n = ParseInt(line);
            from.Append(fmt("%s[discussion #%d](%s%d)", len(from) > 0 ? StrL(", ") : Str(), n, Str(kDiscussionUrl), n));
        }
    }
    if (len(from) == 0 && isFromDiscussion) {
        int n = ParseInt(Str(name.s + 11, len(name) - 11));
        if (n > 0) {
            from.Append(fmt("[discussion #%d](%s%d)", n, Str(kDiscussionUrl), n));
        }
    }
    if (len(from) > 0) {
        out.Append(fmt("From %s\n\n", ToStr(from)));
    }
    out.Append(fmt("[Download script](%s%s)\n\n", Str(kScriptsUrl), name));
    if (len(args) > 0) {
        out.Append(ToStr(args));
        out.AppendChar('\n');
    }
    // the scripts have no ~~~~ of their own
    out.Append(StrL("~~~~js\n"));
    out.Append(source);
    out.Append(StrL("\n~~~~\n"));
}

struct PageWriter {
    str::Builder out;
    Str base; // "Name"
    StrVec words;
    bool dark = false;
    bool isMain = false;
    int nDiagrams = 0;
    // written once a table follows it, while there is a filter
    Str heading;

    void Line(Str line, Str& rest);
    void Run(Str md);
};

void PageWriter::Line(Str line, Str& rest) {
    Str trimmed = Trimmed(line);
    bool isFence = str::StartsWith(trimmed, StrL("```"));
    if (isFence) {
        char* start = rest.s;
        char* end = start;
        Str inner;
        while (NextLine(rest, inner) && !str::StartsWith(Trimmed(inner), StrL("```"))) {
            end = rest.s;
        }
        Str body = Str(start, (int)(end - start));
        if (str::Eq(trimmed, StrL("```commands"))) {
            str::Builder table;
            if (AppendCommands(table, body, words)) {
                if (len(words) > 0) {
                    out.Append(fmt("%s\n\n", heading));
                    heading = {};
                }
                out.Append(ToStr(table));
            }
        } else if (len(words) > 0) {
            // only commands are shown
        } else if (str::Eq(trimmed, StrL("```svg"))) {
            Str theme = dark ? StrL("dark") : StrL("light");
            out.Append(fmt("\n![](diagram/%s/%s/%d.svg)\n\n", base, theme, nDiagrams++));
        } else {
            out.Append(fmt("%s\n%s%s", line, body, StrL("```\n")));
        }
        return;
    }
    if (len(words) > 0) {
        if (str::StartsWith(line, StrL("#"))) {
            heading = line;
        }
        return;
    }
    if (str::Eq(trimmed, StrL(":columns")) || str::Eq(trimmed, StrL(":search:")) || str::Eq(trimmed, StrL(":askai"))) {
        out.AppendChar('\n');
        return;
    }
    if (str::Eq(trimmed, StrL(":ask-ai-to-write-script"))) {
        AppendAskForScript(out);
        return;
    }
    if (str::TrimPrefix(trimmed, StrL(":video "))) {
        int space = str::IndexOfChar(trimmed, ' ');
        out.Append(fmt("\xE2\x96\xB6 [Watch the video](%s)\n", space > 0 ? Str(trimmed.s, space) : trimmed));
        return;
    }
    if (str::Eq(base, StrL("Features")) && AppendFeature(out, line)) {
        return;
    }
    TempStr s = str::ReplaceTemp(line, StrL("](img/"), str::JoinTemp(StrL("]("), Str(kImagesUrl)));
    s = str::ReplaceTemp(s, StrL("src=\"img/"), str::JoinTemp(StrL("src=\""), Str(kImagesUrl)));
    out.Append(s);
    out.AppendChar('\n');
}

void PageWriter::Run(Str md) {
    bool seenTitle = false;
    bool skipping = false;
    Str line;
    while (NextLine(md, line)) {
        // the title is in the row above the page
        if (!seenTitle && str::StartsWith(line, StrL("# "))) {
            seenTitle = true;
            continue;
        }
        if (isMain && str::StartsWith(line, StrL("## "))) {
            skipping = str::Eq(line, StrL("## Misc docs"));
        }
        if (!skipping) {
            Line(line, md);
        }
    }
}

Str ManualPageMarkdown(Str page, Str filter, bool dark) {
    Str source = PageSource(page);
    if (len(source) == 0) {
        return {};
    }
    if (IsScriptPage(page)) {
        str::Builder out;
        AppendScriptPage(out, Str(page.s + 8, len(page) - 8), source);
        return out.TakeStr();
    }
    PageWriter w;
    w.base = WithoutExt(page);
    w.dark = dark;
    w.isMain = str::Eq(page, Str(kManualMainPage));
    if (str::Eq(page, Str(kManualCommandsPage))) {
        SplitWords(w.words, filter);
    }
    w.Run(source);
    return w.out.TakeStr();
}

static Str TitleOf(Str md) {
    Str line;
    while (NextLine(md, line)) {
        if (str::StartsWith(line, StrL("# "))) {
            return Str(line.s + 2, len(line) - 2);
        }
    }
    return {};
}

TempStr ManualPageTitleTemp(Str page) {
    if (!IsScriptPage(page)) {
        return str::DupTemp(TitleOf(PageSource(page)));
    }
    // the list of scripts names them
    Str list = FileData(StrL("Tool-run-javascript-examples.md"));
    Str line, title, url, after;
    while (NextLine(list, line)) {
        if (str::TrimPrefix(line, StrL("- ")) && ParseLink(line, title, url, after) && str::Eq(url, page)) {
            return str::DupTemp(title);
        }
    }
    return str::DupTemp(page);
}

const Vec<ManualLink>& ManualContents() {
    static Vec<ManualLink> links;
    if (len(links) > 0) {
        return links;
    }
    Str md = PageSource(Str(kManualMainPage));
    Str line, section, title, url, after;
    bool inColumns = false;
    while (NextLine(md, line)) {
        if (str::TrimPrefix(line, StrL("## "))) {
            section = line;
        } else if (str::Eq(line, StrL(":columns"))) {
            inColumns = !inColumns;
            if (inColumns && len(section) > 0) {
                VecAppend(links, ManualLink{str::Dup(section), {}, true});
                section = {};
            }
        } else if (inColumns && ParseLink(line, title, url, after) && str::EndsWith(url, StrL(".md"))) {
            VecAppend(links, ManualLink{str::Dup(title), str::Join(WithoutExt(url), StrL(".html")), false});
        }
    }
    return links;
}

// --- search ------------------------------------------------------------------

constexpr int kMaxHits = 32;

static Str PageNameDup(Str file) {
    return str::Join(WithoutExt(file), StrL(".html"));
}

// the first lines of text, for a page whose title matched
static Str FirstLinesDup(Str md) {
    str::Builder out;
    Str line;
    int n = 0;
    while (n < 3 && NextLine(md, line)) {
        if (len(line) == 0 || line.s[0] == '#' || line.s[0] == ':') {
            continue;
        }
        out.Append(n > 0 ? StrL("\n") : Str());
        out.Append(line);
        n++;
    }
    return out.TakeStr();
}

// the first line outside a diagram with all the words, and its neighbors
static Str MatchingLinesDup(Str md, const StrVec& words) {
    Str line, prev;
    bool inDiagram = false;
    while (NextLine(md, line)) {
        if (inDiagram || str::Eq(line, StrL("```svg"))) {
            inDiagram = inDiagram ? !str::Eq(line, StrL("```")) : true;
            prev = {};
            continue;
        }
        if (!HasAllWords(line, words)) {
            prev = line;
            continue;
        }
        Str next;
        NextLine(md, next);
        str::Builder out;
        for (Str s : {prev, line, next}) {
            if (len(s) > 0) {
                out.Append(len(out) > 0 ? StrL("\n") : Str());
                out.Append(s);
            }
        }
        return out.TakeStr();
    }
    return {};
}

void ManualSearch(Str query, Vec<ManualHit>& out) {
    StrVec words;
    SplitWords(words, query);
    if (len(words) == 0) {
        return;
    }
    Vec<ManualHit> inText;
    // a JSON array of file names
    StrVec names;
    Split(&names, FileData(StrL("all-docs.json")), StrL("\""));
    for (Str name : names) {
        if (!str::EndsWith(name, StrL(".md"))) {
            continue;
        }
        if (len(out) + len(inText) >= kMaxHits) {
            break;
        }
        Str md = FileData(name);
        Str title = TitleOf(md);
        if (len(title) == 0) {
            title = Tr("SumatraPDF manual"); // the main page
        }
        if (HasAllWords(title, words)) {
            VecAppend(out, ManualHit{str::Dup(title), PageNameDup(name), FirstLinesDup(md)});
        }
        Str lines = MatchingLinesDup(md, words);
        if (len(lines) > 0) {
            VecAppend(inText, ManualHit{str::Dup(title), PageNameDup(name), lines});
        }
    }
    for (const ManualHit& hit : inText) {
        VecAppend(out, hit);
    }
}

void FreeManualHits(Vec<ManualHit>& hits) {
    for (ManualHit& hit : hits) {
        str::Free(hit.title);
        str::Free(hit.page);
        str::Free(hit.context);
    }
    VecReset(hits);
}

// --- test --------------------------------------------------------------------

bool ManualPages_UnitTest() {
    auto same = [](Str got, Str want) {
        bool ok = str::Eq(got, want);
        if (!ok) {
            fprintf(stderr, "manual page\n got: %s\nwant: %s\n", got.s ? got.s : "", want.s);
        }
        return ok;
    };
    Str md = StrL(
        "# Title\n"
        ":columns\n"
        "[A](A.md)\n"
        ":columns\n"
        "![](img/a b.png)\n"
        "## One\n"
        "```commands\n"
        "IDs,Keys,Palette,Notes\n"
        "CmdA,\"Ctrl + A, |\",Do A,\n"
        "CmdB,`,,\"say \"\"b\"\"\"\n"
        "```\n"
        "## Two\n"
        "```svg\n"
        "<svg/>\n"
        "```\n"
        "```js\n"
        ":columns\n"
        "```\n");
    PageWriter all;
    all.base = StrL("P");
    all.Run(md);
    bool ok = same(ToStr(all.out), StrL("\n[A](A.md)\n\n"
                                        "![](https://files.sumatrapdfreader.org/assets/sumatrapdf/docs/img/a b.png)\n"
                                        "## One\n"
                                        "| IDs | Keys | Palette |\n|---|---|---|\n"
                                        "| `CmdA` | `Ctrl + A, \\|` | Do A |\n"
                                        "| `CmdB` | `` ` `` | say \"b\" |\n\n"
                                        "## Two\n"
                                        "\n![](diagram/P/light/0.svg)\n\n"
                                        "```js\n:columns\n```\n"));
    PageWriter some;
    some.base = StrL("P");
    some.words.Append(StrL("cmdb"));
    some.Run(md);
    ok &= same(ToStr(some.out),
               StrL("## One\n\n| IDs | Keys | Palette |\n|---|---|---|\n| `CmdB` | `` ` `` | say \"b\" |\n\n"));
    Str svg = DiagramWithColors(FindDiagram(StrL("```svg\n<a/>\n```\n```svg\n<b class=\"sv-bar\" x=\"1\"/>\n```\n"), 1),
                                false);
    ok &= same(svg, StrL("<b fill=\"#cfcfcf\" x=\"1\"/>\n"));
    str::Free(svg);
    StrVec none;
    SplitWords(none, StrL(" "));
    ok &= len(none) == 0;
    Str lines = MatchingLinesDup(StrL("a\n```svg\nfoo\n```\nb\nsome Foo here\nc\nd\n"), some.words);
    ok &= len(lines) == 0;
    return ok;
}
