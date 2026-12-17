/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// The pages of the F1 manual as Markdown that MarkdownView can draw. They are
// embedded as the website's .md files, which use a few extensions (:columns,
// ```commands, ```svg, ...) that docs/gen_docs.render.js turns into HTML.

struct ManualLink {
    Str title; // owned
    Str page;  // owned, "Name.html"
    // a heading of the list; it has no page
    bool isSection = false;
};

struct ManualHit {
    Str title;   // owned
    Str page;    // owned
    Str context; // owned, a few lines
};

constexpr const char* kManualMainPage = "SumatraPDF-documentation.html";
constexpr const char* kManualCommandsPage = "Commands.html";

// page is "Name.html" or "scripts/name.js". Null when there is no such page;
// the caller frees it. On the commands page only commands with all the words
// of `filter` are kept. `dark` picks the colors of diagrams.
Str ManualPageMarkdown(Str page, Str filter, bool dark);
TempStr ManualPageTitleTemp(Str page);
// the picture a page of ManualPageMarkdown() names; the caller frees it
Str ManualPagePicture(Str path);
// the links of the main page, for the sidebar. Kept for the program's lifetime
const Vec<ManualLink>& ManualContents();
void ManualSearch(Str query, Vec<ManualHit>& out);
void FreeManualHits(Vec<ManualHit>& hits);

// a question for an AI about SumatraPDF, sent by opening a web page
constexpr int kManualAICount = 5;
Str ManualAIName(int ai);
TempStr ManualAskUrlTemp(int ai, Str question);

bool ManualPages_UnitTest();
