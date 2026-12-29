/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/DirScan.h"
#include "base/File.h"
#include "base/GuessFileType.h"
#include "base/UITask.h"
#include "gui/UIModels.h"
#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "ProgressUpdateUI.h"
#include "TextSelection.h"
#include "TextSearch.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "SearchAndDDE.h"
#include "Translations.h"
#include "FindInFilesCommon.h"

extern "C" {
#include <mupdf/fitz.h>
#include <mupdf/fitz/regexp.h>
}

constexpr int kMaxFileMatches = 5000;

static void FreeRows(Vec<FileSearchHit>& rows) {
    for (auto& row : rows) {
        str::Free(row.path);
        str::Free(row.label);
    }
    VecReset(rows);
}

// The worker owns its input, including a snapshot of open tab paths. Only UI
// tasks touch owner. Stop detaches it, including from already queued batches.
struct FileSearchJob {
    FileSearch* owner = nullptr;
    AtomicInt canceled = 0;
    AtomicInt refs = 2; // window and worker, plus one per queued batch
    Str query;
    Str folder;
    StrVec paths;
    bool recursive = false;
    bool regex = false;
    bool matchCase = false;
    fz_context* ctx = nullptr;
    fz_regex* pattern = nullptr;
    int matches = 0;
    int files = 0;
    int skipped = 0;
    u64 lastUpdate = 0;
    Vec<FileSearchHit> rows;

    ~FileSearchJob() {
        FreeRows(rows);
        str::Free(query);
        str::Free(folder);
        if (pattern) {
            fz_regfree(ctx, pattern);
        }
        fz_drop_context(ctx);
    }

    void Release() {
        if (AtomicIntDec(&refs) == 0) {
            delete this;
        }
    }

    bool Done() { return AtomicIntGet(&canceled) || matches >= kMaxFileMatches; }
    void Publish(bool final, Str error = {});
    bool SearchPage(Str text, Str path, int page, int firstMatch);
    void SearchFile(Str path);
};

struct FileSearchBatch {
    FileSearchJob* job = nullptr;
    Vec<FileSearchHit> rows;
    Str errorKey;
    int matches = 0, files = 0, skipped = 0;
    bool final = false;

    ~FileSearchBatch() {
        FreeRows(rows);
        job->Release();
    }
};

static void ReceiveFileMatches(FileSearchBatch* batch) {
    AutoDelete del(batch);
    FileSearch* owner = batch->job->owner;
    if (!owner) {
        return;
    }
    if (batch->final) {
        owner->Stop();
    }
    VecAppendVec(owner->rows, batch->rows);
    VecReset(batch->rows);
    owner->matches = batch->matches;
    owner->files = batch->files;
    owner->skipped = batch->skipped;
    owner->SetStatus(batch->errorKey);
}

void FileSearchJob::Publish(bool final, Str error) {
    u64 now = GetTickCount64();
    if (AtomicIntGet(&canceled) || (!final && now - lastUpdate < 100)) {
        return;
    }
    lastUpdate = now;
    AutoArenaSavepoint scratch;
    auto* batch = new FileSearchBatch();
    AtomicIntInc(&refs);
    batch->job = this;
    batch->final = final;
    VecAppendVec(batch->rows, rows);
    VecReset(rows);
    batch->matches = matches;
    batch->files = files;
    batch->skipped = skipped;
    batch->errorKey = error;
    if (!uitask::Post(MkFunc0(ReceiveFileMatches, batch), "FileSearch")) {
        delete batch;
    }
}

// Build the excerpt around byte offsets, walking just the nearby characters.
static void FileMatchLabel(FileSearchHit& hit, Str text, int start, int end) {
    int from = start;
    for (int i = 0; i < 32 && from > 0; i++) {
        Utf8CodepointPrev(text, from);
    }
    int to = start;
    for (int i = 0; i < 90 && to < len(text) && (to < end || to - end < 56); i++) {
        Utf8CodepointNext(text, to);
    }
    TempStr snippet = str::DupTemp(Str(text.s + from, to - from));
    // Keep offsets stable when flattening line breaks, including for regex matches.
    for (int i = 0; i < len(snippet); i++) {
        if (str::IsWs(snippet.s[i])) {
            snippet.s[i] = ' ';
        }
    }
    Str prefix = fmt("    %d    %s", hit.page, Str(from ? "..." : ""));
    hit.label = str::Dup(fmt("%s%s%s", prefix, snippet, Str(to < len(text) ? "..." : "")));
    hit.boldStart = len(prefix) + start - from;
    hit.boldLen = std::min(end, to) - start;
}

bool FileSearchJob::SearchPage(Str text, Str path, int page, int firstMatch) {
    // Match offsets are bytes, while GoToFindMatch expects Unicode codepoints.
    int pos = 0;
    int glyph = 0;
    int queryGlyphs = regex ? 0 : Utf8CodepointCount(query);
    const char* s = regex ? CStrTemp(text) : text.s;
    while (pos < len(text) && !Done()) {
        AutoArenaSavepoint scratch;
        int start, end;
        if (regex) {
            fz_regmatch match{};
            int flags = REG_RUNAWAY;
            if (pos > 0 && s[pos - 1] != '\n') {
                flags |= REG_NOTBOL;
            }
            int rc = fz_regexec(ctx, pattern, s + pos, &match, flags);
            if (rc != 0) {
                return rc > 0; // negative means the regexp exceeded its work limit
            }
            start = (int)(match.sub[0].sp - s);
            end = (int)(match.sub[0].ep - s);
        } else {
            Str rest(s + pos, len(text) - pos);
            int i = matchCase ? str::IndexOf(rest, query) : str::IndexOfI(rest, query);
            if (i < 0) {
                break;
            }
            start = pos + i;
            end = start + len(query);
            // Case folding can change the number of UTF-8 bytes.
            if (!matchCase && queryGlyphs != len(query)) {
                Str tail(s + start, len(text) - start);
                end = start + len(Utf8SliceByCodepoints(tail, 0, queryGlyphs));
            }
        }
        glyph += Utf8CodepointCount(Str(s + pos, start - pos));
        if (start == end) {
            if (start >= len(text)) {
                break;
            }
            pos = start;
            Utf8CodepointNext(text, pos);
            glyph++;
            continue;
        }
        if (matches == firstMatch) {
            Str name = path::GetBaseNameTemp(path);
            Str label = str::Dup(fmt("%s    %s", name, path::GetDirTemp(path)));
            VecAppend(rows, FileSearchHit{str::Dup(path), label, 0, 0, 0, 0, len(name)});
        }
        int next = glyph + Utf8CodepointCount(Str(s + start, end - start));
        FileSearchHit hit{{}, {}, page, glyph, next};
        FileMatchLabel(hit, text, start, end);
        VecAppend(rows, hit);
        matches++;
        pos = end;
        glyph = next;
    }
    return true;
}

void FileSearchJob::SearchFile(Str path) {
    AutoArenaSavepoint scratch;
    int firstMatch = matches;
    auto* engine = CreateEngineMupdfFromFile(path, FileType::PDF, 96);
    if (!engine) {
        skipped++;
    } else {
        files++;
        int pages = engine->PageCount();
        for (int i = 1; i <= pages && !Done(); i++) {
            AutoArenaSavepoint pageScratch;
            PageText page = engine->ExtractPageText(i);
            bool ok = SearchPage(page.text, path, i, firstMatch);
            FreePageText(&page);
            if (!ok) {
                skipped++;
                break;
            }
            Publish(false);
        }
        engine->Release();
    }
    Publish(false);
}

static bool CompileFilePattern(FileSearchJob* job) {
    fz_context* ctx = job->ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    if (!ctx) {
        return false;
    }
    fz_try(ctx) {
        job->pattern = fz_regcomp(ctx, CStrTemp(job->query), REG_NEWLINE | (job->matchCase ? 0 : REG_ICASE));
    }
    fz_catch(ctx) {
        fz_ignore_error(ctx);
        return false;
    }
    return true;
}

static void SearchFilesThread(FileSearchJob* job) {
    defer {
        job->Release();
    };
    if (job->regex && !CompileFilePattern(job)) {
        job->Publish(true, TrN("Invalid regular expression"));
        return;
    }
    if (len(job->folder)) {
        if (!dir::Exists(job->folder)) {
            job->Publish(true, TrN("Choose an existing folder"));
            return;
        }
        DirIter dir(job->folder);
        dir.recurse = job->recursive;
        dir.includeDirs = true; // check cancellation even in trees of empty directories
        for (auto* entry : dir) {
            if (job->Done()) {
                break;
            }
            if (entry->isFile && str::EndsWithI(entry->name, StrL(".pdf"))) {
                job->SearchFile(entry->filePath);
            }
        }
    } else {
        for (Str path : job->paths) {
            if (job->Done()) {
                break;
            }
            job->SearchFile(path);
        }
    }
    job->Publish(true);
}

FileSearch::FileSearch() : statusKey(TrN("Search text in PDF files")) {}

FileSearch::~FileSearch() {
    Stop();
    FreeRows(rows);
}

// Keep the last published counts so switching language never restarts a search.
Str FileSearch::StatusTemp() const {
    if (len(statusKey)) return Tr(statusKey);
    Str counts = fmt("%s %d    %s %d    %s %d", Tr("Matches:"), matches, Tr("PDFs:"), files, Tr("Skipped:"), skipped);
    if (matches >= kMaxFileMatches) return fmt("%s    %s", counts, Tr("Result limit reached"));
    return job ? fmt("%s    %s", counts, Tr("Searching...")) : counts;
}

void FileSearch::SetStatus(Str key) {
    statusKey = key;
    updated.Call();
}

void FileSearch::Stop() {
    if (job) {
        job->owner = nullptr;
        AtomicIntSet(&job->canceled, 1);
        job->Release();
        job = nullptr;
    }
}

void FileSearch::Start(Str query, Str folder, bool tabs, bool recursive, bool regex, bool matchCase) {
    Stop();
    FreeRows(rows);
    if (!len(query)) {
        SetStatus(TrN("Enter text to find"));
        return;
    }
    if (!tabs && !len(folder)) {
        SetStatus(TrN("Choose an existing folder"));
        return;
    }
    job = new FileSearchJob();
    job->owner = this;
    job->query = str::Dup(query);
    job->regex = regex;
    job->matchCase = matchCase;
    if (tabs) {
        for (auto* win : gWindows) {
            for (auto* tab : win->Tabs()) {
                if (tab->IsNonDocumentTab() || !len(tab->filePath)) {
                    continue;
                }
                if (tab->ctrl ? IsPdfDoc(tab) : str::EndsWithI(tab->filePath, StrL(".pdf"))) {
                    AppendIfNotExists(&job->paths, tab->filePath);
                }
            }
        }
    } else {
        job->folder = str::Dup(folder);
        job->recursive = recursive;
    }
    SetStatus(TrN("Searching..."));
    ThreadHandle thread = StartThread(MkFunc0(SearchFilesThread, job), StrL("SearchFiles"));
    if (!thread) {
        job->Release();
        Stop();
        SetStatus(TrN("Could not start search"));
        return;
    }
    SafeCloseThreadHandle(&thread);
}

TempStr FileSearchFolderTemp(MainWindow* win) {
    return win->ctrl ? path::GetDirTemp(win->ctrl->GetFilePath()) : TempStr{};
}

void FileSearch::Open(MainWindow* win, int index) {
    if (index < 0 || index >= len(rows)) {
        return;
    }
    FileSearchHit hit = rows[index];
    while (index >= 0 && rows[index].page) {
        index--;
    }
    if (index < 0) {
        return;
    }
    Str path = str::DupTemp(rows[index].path);
    MainWindow* target = FindMainWindowToActivate(path);
    if (!target) {
        target = LoadDocument(win, path);
    }
    if (!target) {
        return;
    }
    if (target != win) {
        target->Focus();
    }
    WindowTab* tab = target->CurrentTab();
    if (tab && hit.page && path::IsSame(path, tab->filePath)) {
        str::FreePtr(&tab->pendingFindText);
        tab->pendingFileMatch = {hit.page, hit.start, hit.end};
        StartPendingSearch(target);
    }
}
