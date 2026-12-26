/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// `SumatraPDF cli <command>`: read and convert documents from a terminal, a
// script or an AI agent. Includes batch and MCP over stdio. Each command
// has --help with examples. See Cli.cpp for the exit codes.

// argv[0] is the command (argv after "cli"). Returns the process exit code.
int CliMain(int argc, char** argv);

class EngineBase;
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
TempStr ReadModeMarkdownTemp(EngineBase*, int pageNo);
struct MarkdownOpts {
    // <!-- page N --> before each page
    bool pageMarkers = true;
    // pictures written next to the file, in <name>_images
    bool images = true;
};
TempStr DocumentToMarkdownTemp(EngineBase* engine, const Vec<int>& pages, Str dest, MarkdownOpts opts,
                               StrVec* imagesOut);
bool ExportStructuredJson(EngineBase*, const Vec<int>& pages, Str dest);
enum class TableExportResult {
    Ok,
    NoTables,
    Failed
};
TableExportResult ExportTablesToXlsx(EngineBase*, const Vec<int>& pages, Str dest);
