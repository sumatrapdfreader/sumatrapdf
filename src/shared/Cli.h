/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// `SumatraPDF cli <command>`: read and convert documents from a terminal, a
// script or an AI agent. Includes batch and MCP over stdio. Each command
// has --help with examples. See Cli.cpp for the exit codes.

// argv[0] is the command (argv after "cli"). Returns the process exit code.
int CliMain(int argc, char** argv);

class EngineBase;
// Match offsets are bytes in the original UTF-8 line. Boxes use page coordinates.
struct PdfTextMatch {
    int start, end;
};
void FindPdfLineMatches(Str line, Str text, bool matchCase, bool whole, Vec<PdfTextMatch>&);
enum class SearchPattern {
    Literal,
    Email,
    Phone,
    Iban,
    Card
};
void FindTextBoxes(EngineBase*, int pageNo, Str text, bool matchCase, Vec<Vec<RectF>*>&, bool whole = false,
                   SearchPattern pattern = SearchPattern::Literal);
#if !OS_WASM
void StartWindowMcp(Str document);

struct CliCtx;
struct WindowMcpRequest {
    Str document;
    Str tool;
    int page = 0;
    CliCtx* command = nullptr;
    int code = 0;
    str::Builder selection;
    Str error; // literal, shared with the stdio thread
};
void DispatchWindowMcp(WindowMcpRequest&);
void RunWindowRead(WindowMcpRequest&, EngineBase*);
#endif
// Page-local source coordinates stay valid across font and window changes.
struct ReadBlock {
    RectF box;
    int index;
    bool picture;
    bool paragraph;
    bool list;
};
struct ReadModePage {
    int pageNo = 0;
    StrVec text;
    StrVec plain;
    StrVec translated;
    Vec<ReadBlock> blocks;
    bool suggestOcr = false;
};
void ExtractReadPage(EngineBase*, int pageNo, ReadModePage&, StrVec& running, bool sample);
Str RenderReadFigure(EngineBase*, int pageNo, RectF box);
struct MarkdownOpts {
    // <!-- page N --> before each page
    bool pageMarkers = true;
    // pictures written next to the file, in <name>_images
    bool images = true;
};
TempStr DocumentToMarkdownTemp(EngineBase* engine, const Vec<int>& pages, Str dest, MarkdownOpts opts,
                               StrVec* imagesOut);
TempStr MarkdownArchiveTemp(EngineBase*, const Vec<int>& pages, MarkdownOpts opts);
bool ExportStructuredJson(EngineBase*, const Vec<int>& pages, Str dest);
enum class TableExportResult {
    Ok,
    NoTables,
    Failed
};
TableExportResult ExportTablesToXlsx(EngineBase*, const Vec<int>& pages, Str dest);
