/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/File.h"
#include "base/UITask.h"
#include "base/Pixmap.h"
#include "gui/UIModels.h"
#include "Settings.h"
#include "DisplayMode.h"
#include "DocumentLayout.h"
#include "DocController.h"
#include "DocProperties.h"
#include "DocumentProperties.h"
#include "EngineBase.h"
#include "DisplayModel.h"
#include "RenderCache.h"
#include "Commands.h"
#include "CommandAvailability.h"
#include "AppSettings.h"
#include "Flags.h"
#include "SumatraTest.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "SplitView.h"
#include "ComparePdf.h"
#include "AnnotPlacement.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "TextSelection.h"
#include "Selection.h"
#include "SelectionHandlers.h"
#include "FileHistory.h"
#include "Favorites.h"
#include "PagePosition.h"
#include "SelectionTranslate.h"
#include "ImageSaveCropResize.h"
#include "base/GuessFileType.h"
#include "FindWindow.h"
#include "FindInFilesCommon.h"
#include "ProgressUpdateUI.h"
#include "TextSearch.h"
#include "FindBar.h"
#include "Toolbar.h"
#include "LinkFollow.h"
#include "SelectTextKeyboard.h"
#include "SelectionToolbar.h"
#include "HomePage.h"
#include "Notifications.h"
#include "AIChatCommon.h"
#include "SumatraDialogs.h"
#include "AnnotEditToolbar.h"
#include "AnnotFilterToolbar.h"
#include "Annotation.h"
#include "Menu.h"
#include "EngineAll.h"
#include "PdfContentEdit.h"
#include "ContentEditCommon.h"
#include "EutlTrust.h"
#include "CommandPalette.h"
#include "PdfTools.h"
#include "ReadAloud.h"
#include "ReadingAutoScroll.h"
#include "ReadingBar.h"
#include "NavFilesInFolder.h"
#include "PerfLog.h"
#include "PdfToolsCommon.h"
#include "SumatraPDFCommon.h"
#include "SumatraControl.h"
#include "Cli.h"
#include "SumatraControlCommon.h"
#include "MarginGaps.h"

static bool WriteControlResponse(ControlConn h, ControlRequest* req);

LayoutProbeState gLayoutProbe;

void LayoutProbeNote(MainWindow* win) {
    if (gLayoutProbe.active && gLayoutProbe.win == win) {
        gLayoutProbe.count++;
    }
}

// Parts of the -dbg-control channel that orig and ng have in common. ng has no
// listener thread on wasm, so nothing calls them there.
#if !OS_WASM

// Window MCP has no general control or file API. While the stdio thread
// waits, use the UI's document and selection only on the UI thread.
struct WindowMcpTask {
    WindowMcpRequest* request;
    DoneEvent done;
};

static void HandleWindowMcp(WindowMcpTask* task) {
    defer {
        task->done.Set();
    };
    auto& req = *task->request;
    MainWindow* win = len(gWindows) ? gWindows[0] : nullptr;
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    EngineBase* engine = tab ? tab->GetEngine() : nullptr;
    if (!engine || !tab->ctrl || !str::Eq(path::NormalizeTemp(tab->filePath), req.document)) {
        req.error = StrL("the shared document must be loaded and selected in the original window");
        return;
    }
    if (!HasPermission(Perm::DiskAccess | Perm::CopySelection) || !engine->allowsCopyingText) {
        req.error = StrL("copying from this document is disabled");
        return;
    }
    if (str::Eq(req.tool, StrL("go_to_page"))) {
        if (!tab->ctrl->ValidPageNo(req.page)) {
            req.error = StrL("page outside the document");
            return;
        }
        tab->ctrl->GoToPage(req.page, true);
    } else if (str::Eq(req.tool, StrL("selection"))) {
        bool textOnly = false;
        req.selection.Append(GetSelectedTextTemp(tab, StrL("\n"), textOnly));
    } else if (str::Eq(req.tool, StrL("highlight_selection"))) {
        AnnotCreateArgs args{AnnotationType::Highlight};
        if (!EngineMupdfIsPdf(engine) || !win->showSelection || !tab->selectionOnPage ||
            !MakeAnnotationsFromSelection(tab, &args)) {
            req.error = StrL("select text or an area in an editable PDF first");
            return;
        }
        RefreshAnnotationLists(tab);
        MainWindowRerender(win);
    } else if (req.command) {
        RunWindowRead(req, engine);
    }
    req.page = tab->ctrl->CurrentPageNo();
}

void DispatchWindowMcp(WindowMcpRequest& req) {
    WindowMcpTask task{&req};
    uitask::Post(MkFunc0(HandleWindowMcp, &task), "WindowMcp");
    task.done.Wait();
}

void TestSplitView(ControlRequest* req) {
    auto* win = len(gWindows) ? gWindows[0] : nullptr;
    if (str::Eq(StringArg(req, 0), StrL("compare"))) {
        AppendTestResult(req, 0, ComparisonStatusTemp(win));
        return;
    }
    auto* other = SplitOther(win);
    if (!other) {
        AppendTestResult(req, 0, StrL("closed"));
        return;
    }
    auto* dm = win->AsFixed();
    auto size = dm->totalViewPortSize;
    auto size2 = other->totalViewPortSize;
    AppendTestResult(
        req, 0,
        fmt("%d %d %d %d %d %d %d %d %d %d %d", dm->CurrentPageNo(), other->CurrentPageNo(), (int)dm->splitStacked,
            (int)dm->splitSecond, (int)(dm->GetEngine() == other->GetEngine()), size.dx, size.dy, size2.dx, size2.dy,
            (int)dm->GetZoomVirtual(), (int)other->GetZoomVirtual()));
}

void TestFindInFiles(ControlRequest* req) {
    MainWindow* win = nullptr;
    auto* search = FileSearchForTest(&win);
    if (!search) {
        AppendTestResult(req, 1, StrL("closed"));
        return;
    }
    Str op = StringArg(req, 0);
    if (str::Eq(op, StrL("start"))) {
        Str opts = StringArg(req, 3);
        search->Start(StringArg(req, 1), StringArg(req, 2), str::Contains(opts, StrL("tabs")),
                      str::Contains(opts, StrL("recursive")), str::Contains(opts, StrL("regex")),
                      str::Contains(opts, StrL("case")));
    } else if (str::Eq(op, StrL("stop"))) {
        search->Stop();
    } else if (str::Eq(op, StrL("open"))) {
        i32 index = -1;
        IntArg(req, 1, index);
        search->Open(win, index);
        DisplayModel* dm = win->AsFixed();
        if (dm) {
            AppendTestResult(req, 0,
                             fmt("%s %d %s", win->ctrl->GetFilePath(), dm->textSearch->startPage,
                                 dm->textSearch->ExtractTextTemp(StrL(" "))));
            return;
        }
    }
    str::Builder out;
    out.Append(fmt("running=%d %s\n", search->job ? 1 : 0, search->StatusTemp()));
    for (auto& row : search->rows) {
        out.Append(row.page ? row.label : row.path);
        out.AppendChar('\n');
    }
    AppendTestResult(req, 0, ToStrTemp(out));
}

void TestPdfAdjustment(ControlRequest* req) {
    WindowTab* tab = len(gWindows) ? gWindows[0]->CurrentTab() : nullptr;
    EngineBase* engine = tab ? tab->GetEngine() : nullptr;
    Str action = StringArg(req, 0);
    if (!EngineMupdfIsPdf(engine)) {
        AppendError(req, StrL("Expected an open PDF"));
        return;
    }
    if (str::Eq(action, StrL("detect"))) {
        i32 page = 0;
        if (!IntArg(req, 1, page) || page < 1 || page > engine->PageCount()) {
            AppendError(req, StrL("Expected a PDF page number"));
            return;
        }
        AppendTestResult(req, 0, fmt("%.1f", (double)DetectPdfPageSkew(engine, page)));
        return;
    }
    Vec<int> pages;
    PdfPageAdjustment adjustment;
    i32 flip = 0;
    i32 trim = 0;
    Str path = StringArg(req, 5);
    if (!ParseDeletePages(StringArg(req, 1), engine->PageCount(), pages) ||
        !ParsePdfAdjustAngle(StringArg(req, 2), adjustment.angle) || !IntArg(req, 3, flip) || flip < 0 ||
        flip > (int)PdfPageFlip::Both || !IntArg(req, 4, trim) || !len(path)) {
        AppendError(req, StrL("Expected page range, angle, flip, trim and output path"));
        return;
    }
    adjustment.flip = (PdfPageFlip)flip;
    adjustment.trimCorners = trim != 0;
    bool ok = false;
    if (str::Eq(action, StrL("preview"))) {
        Pixmap* px = RenderPdfAdjustment(engine, pages[0], adjustment, kPdfAdjustPreviewSize);
        ok = px && SavePixmapAsImageFile(px, path);
        FreePixmap(px);
    } else if (str::Eq(action, StrL("save"))) {
        ok = SaveAdjustedPdf(engine, pages, adjustment, path);
    }
    AppendTestResult(req, ok ? 0 : 1, ok ? StrL("OK") : StrL("PDF page adjustment failed"));
}

// Boxes the current page actually declares (issue #814). Optional int arg is pageNo.
TempStr PageBoxesResultTemp(int pageNo, int* exitCodeOut) {
    str::Builder out;
    auto finish = [&](Str msg, int code) -> TempStr {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };

    if (len(gWindows) == 0) {
        return finish(StrL("NOTREADY no-window"), 2);
    }
    MainWindow* win = gWindows[0];
    if (!win || !win->IsDocLoaded() || !win->ctrl) {
        return finish(StrL("NOTREADY no-doc"), 2);
    }
    DisplayModel* dm = win->AsFixed();
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (!engine) {
        return finish(StrL("ERROR not-fixed-page"), 1);
    }
    if (pageNo < 1) {
        pageNo = win->ctrl->CurrentPageNo();
    }
    if (!win->ctrl->ValidPageNo(pageNo)) {
        return finish(fmt("ERROR bad-page page=%d", pageNo), 1);
    }
    Vec<PdfPageBox> boxes;
    engine->GetPdfPageBoxes(pageNo, boxes);
    str::Builder line;
    line.Append(fmt("OK page=%d show=%d", pageNo, win->showPageBoxes ? 1 : 0));
    for (const PdfPageBox& box : boxes) {
        line.Append(fmt(" %s=%.2f,%.2f,%.2f,%.2f", Str(PdfPageBoxName(box.kind)), box.rect.x, box.rect.y, box.rect.dx,
                        box.rect.dy));
    }
    RectF media = engine->PageMediabox(pageNo);
    RectF content = engine->PageContentBox(pageNo);
    line.Append(fmt(" engineMedia=%.2f,%.2f,%.2f,%.2f", media.x, media.y, media.dx, media.dy));
    line.Append(fmt(" engineContent=%.2f,%.2f,%.2f,%.2f", content.x, content.y, content.dx, content.dy));
    return finish(ToStrTemp(line), 0);
}

void AppendLayoutRect(str::Builder& out, Str name, bool visible, Rect rect) {
    out.Append(
        fmt("item name=%s visible=%d rect=%d,%d,%d,%d\n", name, visible ? 1 : 0, rect.x, rect.y, rect.dx, rect.dy));
}

// Expand SelectionHandlers placeholders against the current tab's selection
// (discussion #6015 ${selectionPosition}).
TempStr SelectionVarsResultTemp(Str pattern, int* exitCodeOut) {
    str::Builder out;
    auto finish = [&](Str msg, int code) -> TempStr {
        out.Append(msg);
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };
    if (len(gWindows) == 0 || !gWindows[0]) {
        return finish(StrL("NOTREADY no-window\n"), 2);
    }
    WindowTab* tab = gWindows[0]->CurrentTab();
    bool isTextOnly = false;
    TempStr sel = tab ? GetSelectedTextTemp(tab, StrL("\n"), isTextOnly) : TempStr{};
    if (len(sel) == 0) {
        sel = StrL("");
    }
    if (str::IsEmptyOrWhiteSpace(pattern)) {
        pattern = StrL("${selectionPosition}");
    }
    TempStr expanded = ExpandSelectionVarsTemp(pattern, sel, false, 0, nullptr, tab);
    out.Append(StrL("pattern="));
    out.Append(pattern);
    out.AppendChar('\n');
    out.Append(StrL("expanded="));
    out.Append(expanded);
    out.AppendChar('\n');
    if (tab && tab->selectionOnPage) {
        out.Append(fmt("nrects=%d\n", len(*tab->selectionOnPage)));
        for (SelectionOnPage& onPage : *tab->selectionOnPage) {
            RectF r = onPage.rect;
            out.Append(fmt("rect=%g,%g,%g,%g page=%d\n", r.x, r.y, r.dx, r.dy, onPage.pageNo));
            if (onPage.HasQuad()) {
                QuadF q = onPage.quad;
                out.Append(fmt("quad=%g,%g %g,%g %g,%g %g,%g\n", q.ul.x, q.ul.y, q.ur.x, q.ur.y, q.ll.x, q.ll.y, q.lr.x,
                               q.lr.y));
            }
        }
    } else {
        out.Append(StrL("nrects=0\n"));
    }
    return finish({}, 0);
}

TempStr DocumentSignaturesResultTemp(int* exitCodeOut) {
    auto finish = [exitCodeOut](Str result, int code) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return str::DupTemp(result);
    };
    if (len(gWindows) == 0) {
        return finish(StrL("NOTREADY no-window"), 2);
    }
    MainWindow* win = gWindows[0];
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (!engine) {
        return finish(StrL("NOTREADY no-fixed-document"), 2);
    }
    EutlRegisterLookup();
    Props props;
    engine->GetProperties(props);
    Str sigs = GetPropValueTemp(props, DocProp::Signatures);
    if (len(sigs) == 0) {
        return finish(StrL("ERROR no-signatures"), 1);
    }
    return finish(str::DupTemp(sigs), 0);
}

TempStr DocumentFontListResultTemp(int* exitCodeOut) {
    auto finish = [exitCodeOut](Str result, int code) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return str::DupTemp(result);
    };
    if (len(gWindows) == 0) {
        return finish(StrL("NOTREADY no-window"), 2);
    }
    MainWindow* win = gWindows[0];
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (!engine) {
        return finish(StrL("NOTREADY no-fixed-document"), 2);
    }
    TempStr fonts = engine->GetPropertyTemp(DocProp::FontList);
    if (len(fonts) == 0) {
        return finish(StrL("ERROR no-fonts"), 1);
    }
    return finish(fmt("OK fonts=%s", fonts), 0);
}

TempStr DocumentPropertiesResultTemp(int* exitCodeOut) {
    auto finish = [exitCodeOut](Str result, int code) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return str::DupTemp(result);
    };
    if (len(gWindows) == 0) {
        return finish(StrL("NOTREADY no-window"), 2);
    }
    MainWindow* win = gWindows[0];
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (!engine) {
        return finish(StrL("NOTREADY no-fixed-document"), 2);
    }
    Props props;
    engine->GetProperties(props);
    str::Builder out;
    out.Append(StrL("OK"));
    int n = len(props);
    for (int i = 0; i < n; i++) {
        TempStr name = PropNameTemp(props[i].prop);
        if (len(name) == 0) {
            continue;
        }
        out.Append(StrL("\n"));
        out.Append(name);
        out.Append(StrL("="));
        out.Append(props[i].val);
    }
    // what Save As offers, and the sniffed type Properties shows
    out.Append(fmt("\ndefaultExt=%s", engine->defaultExt));
    FileType ft = GuessFileTypeFromFile(engine->FilePath());
    out.Append(fmt("\nfileTypeExt=%s", GetExtForFileTypeTemp(ft)));
    return finish(ToStrTemp(out), 0);
}

void DeleteControlArg(ControlArg* arg) {
    if (!arg) {
        return;
    }
    free(arg->bytes);
    str::FreePtr(&arg->str);
    if (arg->list) {
        for (ControlArg* el : *arg->list) {
            DeleteControlArg(el);
        }
        delete arg->list;
    }
    delete arg;
}

void AppendU16(str::Builder& s, u16 v) {
    u8 buf[2] = {(u8)(v & 0xff), (u8)((v >> 8) & 0xff)};
    s.Append(Str((char*)buf, (int)sizeof(buf)));
}

void AppendU32(str::Builder& s, u32 v) {
    u8 buf[4] = {(u8)(v & 0xff), (u8)((v >> 8) & 0xff), (u8)((v >> 16) & 0xff), (u8)((v >> 24) & 0xff)};
    s.Append(Str((char*)buf, (int)sizeof(buf)));
}

void AppendArgEnd(str::Builder& s) {
    AppendU16(s, (u16)ControlArgType::End);
}

void AppendArgInt(str::Builder& s, i32 v) {
    AppendU16(s, (u16)ControlArgType::Int32);
    AppendU32(s, (u32)v);
}

void AppendArgString(str::Builder& s, Str str) {
    if (len(str) == 0) {
        str = StrL("");
    }
    size_t n = (size_t)str.len;
    AppendU16(s, (u16)ControlArgType::String);
    AppendU32(s, (u32)n);
    s.Append(str);
    s.AppendChar(0);
}

void DeleteControlRequest(ControlRequest* req) {
    if (!req) {
        return;
    }
    for (ControlArg* arg : req->args) {
        DeleteControlArg(arg);
    }
    delete req;
}

static ControlArg* ArgAt(ControlRequest* req, size_t idx, ControlArgType type) {
    if (idx >= (size_t)len(req->args)) {
        return nullptr;
    }
    ControlArg* arg = req->args[(int)idx];
    if (arg->type != type) {
        return nullptr;
    }
    return arg;
}

Str StringArg(ControlRequest* req, size_t idx) {
    ControlArg* arg = ArgAt(req, idx, ControlArgType::String);
    return arg ? arg->str : Str{};
}

bool IntArg(ControlRequest* req, size_t idx, i32& valOut) {
    ControlArg* arg = ArgAt(req, idx, ControlArgType::Int32);
    if (!arg) {
        return false;
    }
    valOut = arg->intVal;
    return true;
}

void AppendError(ControlRequest* req, Str msg) {
    req->results.Reset();
    AppendArgInt(req->results, -1);
    AppendArgString(req->results, msg);
    AppendArgEnd(req->results);
}

void AppendTestResult(ControlRequest* req, int exitCode, Str result) {
    AppendArgInt(req->results, exitCode);
    AppendArgString(req->results, result);
    AppendArgEnd(req->results);
}

bool ParseArgList(PacketReader& r, Vec<ControlArg*>* args, bool explicitCount, u16 count) {
    for (u16 i = 0; !explicitCount || i < count; i++) {
        ControlArg* arg = nullptr;
        if (!ParseArg(r, &arg)) {
            return false;
        }
        if (!arg) {
            return !explicitCount;
        }
        VecAppend(*args, arg);
    }
    return true;
}

// Pause between polls of a Wait* loop: fine-grained at first, so a test's
// timing of a short wait isn't quantized to 20 ms, coarser once it drags on
// since each poll repaints
void ControlPollSleep(u64 startMs) {
    constexpr u64 kFineForMs = 200;
    bool fine = GetTickCount64() - startMs < kFineForMs;
    SleepInMs(fine ? 5 : 20);
}

// Block on the control thread until visible tiles are cached at target
// resolution, or until timeoutMs. Optional first int arg is the timeout.
static void RunWaitRenderIdle(ControlRequest* req) {
    i32 timeoutMs = 15000;
    IntArg(req, 0, timeoutMs);
    if (timeoutMs < 1) {
        timeoutMs = 1;
    }
    u64 start = GetTickCount64();
    u64 deadline = start + (u64)timeoutMs;
    for (;;) {
        req->done.Reset();
        uitask::Post(MkFunc0<ControlRequest>(SnapshotRenderIdle, req), "WaitRenderIdle");
        req->done.Wait();
        if (req->idleState == RenderIdleState::Idle) {
            AppendTestResult(req, 0, req->idleInfo[0] ? Str(req->idleInfo) : StrL("idle"));
            return;
        }
        if (GetTickCount64() >= deadline) {
            Str kind = req->idleState == RenderIdleState::NotReady ? StrL("timeout-notready") : StrL("timeout-busy");
            AppendTestResult(req, 1, req->idleInfo[0] ? fmt("%s %s", kind, Str(req->idleInfo)) : kind);
            return;
        }
        ControlPollSleep(start);
    }
}

// Block on the control thread until the restored session's tabs have loaded.
static void RunWaitSessionRestored(ControlRequest* req) {
    i32 timeoutMs = 15000;
    IntArg(req, 0, timeoutMs);
    if (timeoutMs < 1) {
        timeoutMs = 1;
    }
    u64 start = GetTickCount64();
    u64 deadline = start + (u64)timeoutMs;
    for (;;) {
        req->done.Reset();
        uitask::Post(MkFunc0<ControlRequest>(SnapshotSessionRestore, req), "WaitSessionRestored");
        req->done.Wait();
        if (req->idleState == RenderIdleState::Idle) {
            AppendTestResult(req, 0, req->idleInfo[0] ? Str(req->idleInfo) : StrL("restored"));
            return;
        }
        if (GetTickCount64() >= deadline) {
            AppendTestResult(req, 1, req->idleInfo[0] ? fmt("timeout %s", Str(req->idleInfo)) : StrL("timeout"));
            return;
        }
        ControlPollSleep(start);
    }
}

#if OS_WIN

bool ReadExact(HANDLE h, void* data, DWORD n) {
    u8* d = (u8*)data;
    DWORD total = 0;
    while (total < n) {
        DWORD nRead = 0;
        if (!ReadFile(h, d + total, n - total, &nRead, nullptr) || nRead == 0) {
            return false;
        }
        total += nRead;
    }
    return true;
}

bool WriteExact(HANDLE h, Str data) {
    const u8* d = (const u8*)data.s;
    int total = 0;
    while (total < data.len) {
        DWORD nWritten = 0;
        if (!WriteFile(h, d + total, (DWORD)(data.len - total), &nWritten, nullptr) || nWritten == 0) {
            return false;
        }
        total += (int)nWritten;
    }
    return true;
}

static WStr FullPipeNameOwned(Str pipeName) {
    if (str::StartsWith(pipeName, StrL(R"(\\.\pipe\)"))) {
        return ToWStr(pipeName);
    }
    TempStr fullName = str::JoinTemp(StrL(R"(\\.\pipe\)"), pipeName);
    return ToWStr(fullName);
}

static WStr gControlPipeName;
static volatile LONG gControlStop = 0;
static HANDLE gControlListenerExited = nullptr;

struct ControlConnArg {
    HANDLE pipe;
};

// One thread per client: the async client stays connected while tests also
// make short synchronous requests (scroll position) on a second connection.
static void ControlConnThread(ControlConnArg* arg) {
    HANDLE pipe = arg->pipe;
    delete arg;
    bool stop = ProcessControlConnection(pipe);
    // DisconnectNamedPipe discards data the client hasn't read yet; wait
    // until it has, or the Quit reply is lost and the client sees EPIPE
    FlushFileBuffers(pipe);
    DisconnectNamedPipe(pipe);
    CloseHandle(pipe);
    if (!stop) {
        return;
    }
    // wake the listener blocked in ConnectNamedPipe so it can exit. It may be
    // between instances (no pipe to open yet) or all instances busy: retry
    InterlockedExchange(&gControlStop, 1);
    for (int i = 0; i < 300; i++) {
        if (WaitForSingleObject(gControlListenerExited, 0) == WAIT_OBJECT_0) {
            return;
        }
        HANDLE h = CreateFileW(gControlPipeName.s, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
        WaitForSingleObject(gControlListenerExited, 10);
    }
}

void SumatraControlThread(ControlThreadArg* arg) {
    gControlPipeName = FullPipeNameOwned(arg->pipeName);
    str::FreePtr(&arg->pipeName);
    delete arg;
    gControlListenerExited = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    constexpr DWORD kMaxConns = 8;
    while (!gControlStop) {
        HANDLE pipe =
            CreateNamedPipeW(gControlPipeName.s, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                             kMaxConns, 64 * 1024, 64 * 1024, 0, nullptr);
        if (pipe == INVALID_HANDLE_VALUE) {
            DWORD err = GetLastError();
            // all kMaxConns instances connected: wait for one to disconnect
            if (err == ERROR_PIPE_BUSY) {
                SleepInMs(50);
                continue;
            }
            logf("CreateNamedPipeW failed for control pipe, err=%u\n", (unsigned)err);
            break;
        }
        BOOL connected = ConnectNamedPipe(pipe, nullptr) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
        if (!connected || gControlStop) {
            CloseHandle(pipe);
            continue;
        }
        RunAsync(MkFunc0(ControlConnThread, new ControlConnArg{pipe}), StrL("SumatraControlConn"));
    }
    SetEvent(gControlListenerExited);
}

#endif // OS_WIN

static ControlRequest* ReadControlRequest(ControlConn h) {
    u32 size = 0;
    if (!ReadExact(h, &size, sizeof(size))) {
        return nullptr;
    }
    if (size < 4 || size > 16 * 1024 * 1024) {
        return nullptr;
    }
    u8* data = AllocArray<u8>((int)size);
    if (!ReadExact(h, data, size)) {
        free(data);
        return nullptr;
    }

    PacketReader r{data, size};
    ControlRequest* req = new ControlRequest();
    if (!r.ReadU16(req->cmd) || !r.ReadU16(req->reqId) || !ParseArgList(r, &req->args, false)) {
        DeleteControlRequest(req);
        free(data);
        return nullptr;
    }
    free(data);
    return req;
}

ControlServeResult ServeControlRequest(ControlConn h, ControlExecFn execOnUi) {
    ControlServeResult res;
    ControlRequest* req = ReadControlRequest(h);
    if (!req) {
        return res;
    }
    res.hadRequest = true;
    res.isQuit = ControlCmdEndsListener(req->cmd);
    if (req->cmd == (u16)ControlCmd::CrashMe) {
        log(StrL("ControlCmd::CrashMe\n"));
        CrashMe();
    }
    switch (ControlFrameActionFor(req->cmd)) {
        case ControlFrameAction::WaitRenderIdle:
            RunWaitRenderIdle(req);
            break;
        case ControlFrameAction::WaitSessionRestored:
            RunWaitSessionRestored(req);
            break;
        case ControlFrameAction::RunOnUi:
            if (execOnUi) {
                execOnUi(req);
            }
            break;
    }
    res.wrote = WriteControlResponse(h, req);
    DeleteControlRequest(req);
    return res;
}

static bool WriteControlResponse(ControlConn h, ControlRequest* req) {
    str::Builder payload;
    AppendU16(payload, req->reqId);
    payload.Append(ToStr(req->results));

    str::Builder packet;
    AppendU32(packet, (u32)len(payload));
    packet.Append(ToStr(payload));
    return WriteExact(h, ToStr(packet));
}

// "OK page=<n> x=<x> y=<y> visible=<n>": the first window's scroll position, in
// page units, and how many pages are on screen (0 = the view is blank)
TempStr ScrollStateResultTemp(int* exitCodeOut) {
    *exitCodeOut = 2;
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    DisplayModel* dm = win && win->IsDocLoaded() ? win->AsFixed() : nullptr;
    if (!dm) {
        return fmt("NOTREADY no-doc\n");
    }
    ScrollState ss = dm->GetScrollState();
    int nVisible = 0;
    for (int pageNo = 1; pageNo <= dm->PageCount(); pageNo++) {
        if (dm->PageVisible(pageNo)) {
            nVisible++;
        }
    }
    *exitCodeOut = 0;
    return fmt("OK page=%d x=%g y=%g visible=%d\n", ss.page, ss.x, ss.y, nVisible);
}

// op "boxes": "OK" then one line per page,
//   page=N media=x,y,dx,dy layout=x,y,dx,dy zbox=x,y,dx,dy zoom=Z trimmed=E header=0|1 footer=0|1
// op "gaps": "OK" then one line per gap: above=N below=M badge=x,y,dx,dy open=0|1 trimmed=0|1
// op "scan" / "wait": "OK state=none|running|done pages=N hfTop=T hfBottom=B headers=0|1"
TempStr TrimTestResultTemp(Str op, int* exitCodeOut) {
    *exitCodeOut = 2;
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    DisplayModel* dm = win && win->IsDocLoaded() ? win->AsFixed() : nullptr;
    if (!dm) {
        return fmt("NOTREADY no-doc\n");
    }
    str::Builder res;
    if (str::Eq(op, StrL("boxes"))) {
        res.Append(StrL("OK\n"));
        for (int pageNo = 1; pageNo <= dm->PageCount(); pageNo++) {
            RectF m = dm->PageMediaBox(pageNo);
            RectF l = dm->PageMediaBoxForLayout(pageNo);
            RectF z = dm->PageZoomBox(pageNo);
            const PageTrimInfo* t = dm->PageTrim(pageNo);
            bool hasBody = t && t->hasBody;
            res.Append(fmt("page=%d media=%g,%g,%g,%g", pageNo, m.x, m.y, m.dx, m.dy));
            res.Append(fmt(" layout=%g,%g,%g,%g", l.x, l.y, l.dx, l.dy));
            res.Append(fmt(" zbox=%g,%g,%g,%g", z.x, z.y, z.dx, z.dy));
            res.Append(fmt(" zoom=%g trimmed=%d", (double)dm->GetZoomReal(pageNo), dm->PageMarginTrimmedEdges(pageNo)));
            res.Append(fmt(" header=%d footer=%d\n", (int)(hasBody && t->body.hasHeader),
                           (int)(hasBody && t->body.hasFooter)));
        }
    } else if (str::Eq(op, StrL("gaps"))) {
        res.Append(StrL("OK\n"));
        Vec<MarginGap> gaps;
        CollectMarginGaps(win, gaps);
        for (const MarginGap& g : gaps) {
            res.Append(fmt("above=%d below=%d badge=%d,%d,%d,%d open=%d trimmed=%d\n", g.above, g.below, g.badge.x,
                           g.badge.y, g.badge.dx, g.badge.dy, (int)MarginGapOpen(dm, g), (int)MarginGapTrimmed(dm, g)));
        }
    } else if (str::Eq(op, StrL("scan")) || str::Eq(op, StrL("wait"))) {
        Str state = StrL("none");
        if (dm->trimScanRunning) {
            state = StrL("running");
        } else if (len(dm->pageTrims) > 0) {
            state = StrL("done");
        }
        res.Append(fmt("OK state=%s pages=%d hfTop=%g hfBottom=%g headers=%d cache=%d\n", state, len(dm->pageTrims),
                       (double)dm->hfTopPt, (double)dm->hfBottomPt, (int)dm->trimScanHasBands,
                       (int)dm->trimScanFromCache));
    } else {
        return fmt("ERROR unknown op '%s'\n", op);
    }
    *exitCodeOut = 0;
    return str::DupTemp(ToStr(res));
}

static Str ContentKindName(PdfElemKind kind) {
    switch (kind) {
        case PdfElemKind::Text:
            return StrL("text");
        case PdfElemKind::Image:
            return StrL("image");
        case PdfElemKind::Path:
            return StrL("path");
        case PdfElemKind::Shading:
            return StrL("shading");
        case PdfElemKind::Form:
            return StrL("form");
    }
    return StrL("?");
}

// op "list" page: "OK" then one line per element
//   idx kind bbox=x,y,dx,dy bg=0|1 size=F text='...'
// op "move" page idx dx dy / "scale" page idx sx sy (around the element's
// top-left) / "delete" page idx / "settext" page idx utf8: "OK" or "ERR reason".
// Each op loads the page's content fresh and is one undo step.
// The mode: "mode" on|off, "state" -> "OK on=0|1 sel=page:idx hover=page:idx
// editing=0|1", "select" page idx, "selrect" -> "OK x y dx dy" (canvas pixels).
TempStr ContentEditTestResultTemp(Str op, Str pageArg, Str idxArg, Str a, Str b, int* exitCodeOut) {
    *exitCodeOut = 2;
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    DisplayModel* dm = win && win->IsDocLoaded() ? win->AsFixed() : nullptr;
    if (!dm) {
        return fmt("NOTREADY no-doc\n");
    }
    if (str::Eq(op, StrL("export-review"))) {
        Str err = ExportAnnotationsTemp(win->CurrentTab(), pageArg);
        *exitCodeOut = len(err) ? 2 : 0;
        return fmt("%s", len(err) ? err : StrL("OK"));
    }
    if (str::Eq(op, StrL("review"))) {
        Vec<Annotation*> annots;
        auto* engine = dm->GetEngine();
        int page = ParseInt(pageArg);
        if (page < 1 || page > dm->PageCount()) return fmt("ERR bad page");
        EngineMupdfLoadAnnotsForPage(engine, page);
        EngineMupdfGetPageAnnotations(engine, page, annots);
        int index = ParseInt(idxArg);
        if (!VecIsValidIndex(annots, index)) return fmt("ERR bad annotation");
        auto* annot = annots[index];
        SetSelectedAnnotation(win->CurrentTab(), annot);
        if (len(a)) SetReviewStatus(annot, (ReviewStatus)ParseInt(a));
        *exitCodeOut = 0;
        return fmt("OK %s", ReviewLabel(GetReviewStatus(annot)));
    }
    if (str::Eq(op, StrL("pdf-size"))) {
        PdfSizeBreakdown sizes;
        if (!EngineMupdfSizeBreakdown(dm->GetEngine(), sizes)) return fmt("ERR unavailable");
        *exitCodeOut = 0;
        return fmt("%lld %lld %lld %lld %lld %lld", sizes.total, sizes.images, sizes.fonts, sizes.content,
                   sizes.attachments, sizes.other);
    }
    // Drive the same fields, validation and action as both PDF tool dialogs.
    if (str::Eq(op, StrL("pdf-tool"))) {
        int cmd = GetCommandIdByName(pageArg);
        auto* tab = win->CurrentTab();
        if (!IsPdfDoc(tab) || !len(PdfLayoutTitle(cmd))) return fmt("ERR not a PDF tool");
        PdfLayoutForm form;
        form.Init(cmd, tab, dm->CurrentPageNo());
        StrVec fields;
        Split(&fields, idxArg, StrL("\t"), false);
        if (len(fields) != form.n) return fmt("ERR expected %d fields, got %d", form.n, len(fields));
        for (int i = 0; i < form.n; i++) {
            auto* field = form.rows[i];
            if (len(field->choices)) {
                field->sel = ParseInt(fields[i]);
                if (field->sel < 0 || field->sel >= len(field->choices)) return fmt("ERR bad choice");
            } else
                field->text = fields[i];
        }
        Str err = form.Validate(dm->PageCount(), tab->filePath, a);
        if (len(err)) return fmt("ERR %s", err);
        if (form.InPlace())
            form.RunInPlace(tab, str::Eq(b, StrL("next")));
        else {
            auto* job = form.NewJob(dm->GetEngine(), tab->filePath, a);
            if (!job || RunPdfToolJobNow(job) != 0) return fmt("ERR save failed");
        }
        *exitCodeOut = 0;
        if (form.presetCommand) return fmt("OK %s", FindCustomCommand(form.presetCommand)->definition);
        return fmt("OK %s", form.Hint());
    }
    if (str::Eq(op, StrL("mode"))) {
        bool want = str::Eq(pageArg, StrL("on"));
        if (want != IsContentEditOn(win)) {
            ToggleContentEdit(win);
        }
        *exitCodeOut = want == IsContentEditOn(win) ? 0 : 2;
        return fmt("%s on=%d\n", Str(*exitCodeOut == 0 ? "OK" : "ERR"), (int)IsContentEditOn(win));
    }
    if (str::Eq(op, StrL("state"))) {
        *exitCodeOut = 0;
        return fmt("OK %s\n", ContentEditStateTemp(win));
    }
    if (str::Eq(op, StrL("selrect"))) {
        Rect rc;
        if (!ContentEditSelectionRect(win, &rc)) {
            return fmt("ERR no selection\n");
        }
        *exitCodeOut = 0;
        return fmt("OK %d %d %d %d\n", rc.x, rc.y, rc.dx, rc.dy);
    }
    int pageNo = ParseInt(pageArg);
    if (pageNo < 1 || pageNo > dm->PageCount()) {
        return fmt("ERR bad page '%s'\n", pageArg);
    }
    if (str::Eq(op, StrL("select"))) {
        bool sel = ContentEditSelect(win, pageNo, ParseInt(idxArg));
        *exitCodeOut = sel ? 0 : 2;
        return fmt("%s\n", Str(sel ? "OK" : "ERR can't select (mode off or no such element)"));
    }
    EngineBase* engine = dm->GetEngine();
    PdfPageContent* pc = PdfContentLoad(engine, pageNo);
    if (!pc) {
        return fmt("ERR can't load the content of page %d\n", pageNo);
    }
    str::Builder res;
    bool ok = true;
    if (str::Eq(op, StrL("list"))) {
        res.Append(StrL("OK\n"));
        for (int i = 0; i < PdfContentCount(pc); i++) {
            PdfElem* el = PdfContentElem(pc, i);
            res.Append(fmt("%d %s bbox=%g,%g,%g,%g bg=%d size=%g text='%s'\n", i, ContentKindName(el->kind),
                           (double)el->bbox.x, (double)el->bbox.y, (double)el->bbox.dx, (double)el->bbox.dy,
                           (int)el->background, (double)el->fontSize, el->text));
        }
    } else {
        int idx = ParseInt(idxArg);
        PdfElem* el = PdfContentElem(pc, idx);
        if (!el) {
            PdfContentFree(pc);
            return fmt("ERR bad element '%s'\n", idxArg);
        }
        const char* err = nullptr;
        if (str::Eq(op, StrL("move"))) {
            PdfEditMatrix m;
            m.e = (float)atof(CStrTemp(a));
            m.f = (float)atof(CStrTemp(b));
            ok = PdfContentTransformElem(engine, pc, idx, m);
        } else if (str::Eq(op, StrL("scale"))) {
            PdfEditMatrix m;
            m.a = (float)atof(CStrTemp(a));
            m.d = (float)atof(CStrTemp(b));
            m.e = el->bbox.x * (1 - m.a);
            m.f = el->bbox.y * (1 - m.d);
            ok = PdfContentTransformElem(engine, pc, idx, m);
        } else if (str::Eq(op, StrL("delete"))) {
            ok = PdfContentDeleteElem(engine, pc, idx);
        } else if (str::Eq(op, StrL("settext"))) {
            ok = PdfContentSetText(engine, pc, idx, a, &err);
        } else {
            PdfContentFree(pc);
            return fmt("ERR unknown op '%s'\n", op);
        }
        if (!ok) {
            res.Append(fmt("ERR %s\n", Str(err ? err : "the page could not be changed")));
        } else {
            res.Append(StrL("OK\n"));
            // the mode's loaded pages no longer match
            ContentEditForgetPages(win);
            ContentEditRefreshAfterEdit(win);
        }
    }
    PdfContentFree(pc);
    *exitCodeOut = ok ? 0 : 2;
    return str::DupTemp(ToStr(res));
}

// "CmdToggleMirror on" => "OK hasState=1 known=1 on=0": whether the definition
// kept its state argument, and the command's state in the first window
TempStr ToggleCmdResultTemp(Str definition, int* exitCodeOut) {
    *exitCodeOut = 2;
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    if (!win) {
        return fmt("NOTREADY no-window\n");
    }
    CustomCommand* cmd = CreateCommandFromDefinition(definition);
    if (!cmd) {
        return fmt("ERROR can't parse '%s'\n", definition);
    }
    bool hasState = GetCommandArg(cmd, kCmdArgState) != nullptr;
    bool on = false;
    bool known = ToggleCmdState(win, cmd, cmd->origId, on);
    *exitCodeOut = 0;
    return fmt("OK hasState=%d known=%d on=%d\n", (int)hasState, (int)known, (int)on);
}

// "OK differ=N": pixels of page 1 that a Clone() of the current document
// renders differently from the document itself. Printing renders from a clone.
TempStr CloneRenderDiffTemp(int* exitCodeOut) {
    *exitCodeOut = 2;
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    EngineBase* engine = tab ? tab->GetEngine() : nullptr;
    if (!engine) {
        return fmt("NOTREADY no-doc\n");
    }
    EngineBase* clone = engine->Clone();
    if (!clone) {
        return fmt("ERROR clone failed\n");
    }
    RenderPageArgs args(1, 1.f, 0, nullptr, RenderTarget::Export);
    Pixmap* a = engine->RenderPage(args);
    Pixmap* b = clone->RenderPage(args);
    Pixmap* ra = EnsureReadablePixmap(a);
    Pixmap* rb = EnsureReadablePixmap(b);
    TempStr res;
    if (!ra || !rb || ra->width != rb->width || ra->height != rb->height) {
        res = fmt("ERROR render failed\n");
    } else {
        int differ = 0;
        for (int y = 0; y < ra->height; y++) {
            const u8* pa = ra->data + ((size_t)y * (size_t)ra->stride);
            const u8* pb = rb->data + ((size_t)y * (size_t)rb->stride);
            for (int x = 0; x < ra->width * 4; x += 4) {
                differ += (pa[x] != pb[x] || pa[x + 1] != pb[x + 1] || pa[x + 2] != pb[x + 2]) ? 1 : 0;
            }
        }
        *exitCodeOut = 0;
        res = fmt("OK differ=%d\n", differ);
    }
    if (ra != a) {
        FreePixmap(ra);
    }
    if (rb != b) {
        FreePixmap(rb);
    }
    FreePixmap(a);
    FreePixmap(b);
    SafeEngineRelease(&clone);
    return res;
}

// "OK errors=1 shown=0": whether the current document has load errors and
// whether the "Errors in document" notification shows them
TempStr DocErrorsResultTemp(int* exitCodeOut) {
    *exitCodeOut = 2;
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    DisplayModel* dm = win && win->IsDocLoaded() ? win->AsFixed() : nullptr;
    if (!dm) {
        return str::DupTemp(StrL("NOTREADY no-doc\n"));
    }
    *exitCodeOut = 0;
    int errors = dm->GetEngine()->HasErrors() ? 1 : 0;
    int shown = IsDocErrorsNotifShown(win) ? 1 : 0;
    return fmt("OK errors=%d shown=%d\n", errors, shown);
}

TempStr FavoriteNavResultTemp(Str action, int pageNo, int* exitCodeOut) {
    str::Builder out;
    auto finish = [&](Str msg, int code) -> TempStr {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };

    if (len(gWindows) == 0) {
        return finish(StrL("NOTREADY no-window"), 2);
    }
    MainWindow* win = gWindows[0];
    if (!win || !win->IsDocLoaded() || !win->ctrl) {
        return finish(StrL("NOTREADY no-doc"), 2);
    }

    TempStr menuIds;
    if (str::EqI(action, StrL("add"))) {
        if (!win->ctrl->ValidPageNo(pageNo)) {
            return finish(fmt("ERROR bad-page page=%d", pageNo), 1);
        }
        AddFavoriteSilent(win, pageNo);
    } else if (str::EqI(action, StrL("goto"))) {
        if (!win->ctrl->ValidPageNo(pageNo)) {
            return finish(fmt("ERROR bad-page page=%d", pageNo), 1);
        }
        win->ctrl->GoToPage(pageNo, true);
    } else if (str::EqI(action, StrL("goto-fav"))) {
        if (!win->ctrl->ValidPageNo(pageNo)) {
            return finish(fmt("ERROR bad-page page=%d", pageNo), 1);
        }
        FileState* fs = FileHistoryFindByPath(win->ctrl->GetFilePath());
        Favorite* fav = nullptr;
        if (fs && fs->favorites) {
            for (Favorite* f : *fs->favorites) {
                if (ParseStoredPagePos(f->pageNo).pageNo == pageNo) {
                    fav = f;
                    break;
                }
            }
        }
        if (!fav) {
            return finish(fmt("ERROR no-fav page=%d", pageNo), 1);
        }
        JumpToFavorite(win, fav);
    } else if (str::EqI(action, StrL("next"))) {
        GoToNextFavorite(win, true);
    } else if (str::EqI(action, StrL("prev"))) {
        GoToNextFavorite(win, false);
    } else if (str::EqI(action, StrL("page"))) {
        // report only
    } else if (str::EqI(action, StrL("list"))) {
        // the current file's favorites in order: "OK manual=1 Intro@2,-@1"
        FileState* fs = FileHistoryFindByPath(win->ctrl->GetFilePath());
        out.Append(fmt("OK manual=%d ", str::EqI(gSettings->favoritesOrder, StrL("manual")) ? 1 : 0));
        int n = (fs && fs->favorites) ? len(*fs->favorites) : 0;
        for (int i = 0; i < n; i++) {
            Favorite* f = (*fs->favorites)[i];
            out.Append(i > 0 ? StrL(",") : StrL(""));
            out.Append(fmt("%s@%d", len(f->name) > 0 ? f->name : StrL("-"), ParseStoredPagePos(f->pageNo).pageNo));
        }
        return finish({}, 0);
    } else if (ControlFavoritesMenu(win, action, &menuIds)) {
        return finish(menuIds, 0);
    } else {
        return finish(fmt("ERROR unknown-action action=%s", action), 1);
    }

    int cur = win->ctrl->CurrentPageNo();
    int y = -1;
    DisplayModel* dm = win->AsFixed();
    if (dm) {
        ScrollState ss = dm->GetScrollState();
        y = (int)ss.y;
        cur = ss.page;
    }
    return finish(fmt("OK page=%d y=%d", cur, y), 0);
}

// the first window's word count notification (#6489): "OK <text>", "OK" while there's none
TempStr WordCountResultTemp(int* exitCodeOut) {
    *exitCodeOut = 2;
    if (len(gWindows) == 0 || !gWindows[0]->IsDocLoaded()) {
        return str::DupTemp(StrL("NOTREADY no-doc\n"));
    }
    *exitCodeOut = 0;
    TempStr msg = WordCountNotifMsgTemp(gWindows[0]);
    return fmt("OK %s\n", msg);
}

// the Show Selected Text window's text (#6496, #6668): "OK <text>"
TempStr SelectedTextResultTemp(int* exitCodeOut) {
    *exitCodeOut = 2;
    if (len(gWindows) == 0 || !gWindows[0]->IsDocLoaded()) {
        return str::DupTemp(StrL("NOTREADY no-doc\n"));
    }
    *exitCodeOut = 0;
    return fmt("OK %s", SelectedTextWindowTextTemp());
}

// the first window's page info tip (#6492): "OK <text>", "OK" while it's not shown
TempStr PageInfoTextResultTemp(int* exitCodeOut) {
    *exitCodeOut = 2;
    if (len(gWindows) == 0 || !gWindows[0]->IsDocLoaded()) {
        return str::DupTemp(StrL("NOTREADY no-doc\n"));
    }
    *exitCodeOut = 0;
    NotificationWnd* wnd = GetNotificationForGroup(gWindows[0], kNotifPageInfo);
    TempStr msg = wnd ? NotificationGetMessageTemp(wnd) : TempStr{};
    return fmt("OK %s\n", msg);
}

// the first window's page info bar (#6494): where it is and what it says
TempStr PageInfoBarResultTemp(int* exitCodeOut) {
    *exitCodeOut = 2;
    if (len(gWindows) == 0 || !gWindows[0]->IsDocLoaded()) {
        return str::DupTemp(StrL("NOTREADY no-doc\n"));
    }
    *exitCodeOut = 0;
    MainWindow* win = gWindows[0];
    Str place = StrL("none");
    if (PageInfoBarShown(win)) {
        place = GetPageInfoBarMode() == PageInfoBarMode::Bottom ? StrL("row") : StrL("overlay");
    }
    TempStr left;
    TempStr right;
    PageInfoBarTextTemp(win, &left, &right);
    TempStr res = fmt("OK place=%s %s\nleft=%s\nright=%s\n", place, PageInfoBarGeometryTemp(win), left, right);

    // the reading progress bar (#6572), in canvas coordinates
    Rect done, rest;
    if (!ProgressBarCanvasRects(win, &done, &rest)) {
        return str::JoinTemp(res, StrL("progress=none\n"));
    }
    auto hex = [](Color c) { return fmt("%02x%02x%02x", (int)GetRed(c), (int)GetGreen(c), (int)GetBlue(c)); };
    return fmt("%sprogress=%d,%d,%d,%d done=%d doneCol=%s restCol=%s\n", res, done.x, done.y, done.dx + rest.dx,
               done.dy, done.dx, hex(ProgressBarDoneColor()), hex(ProgressBarRestColor()));
}

// action: "get" | "r2l" | "presentation" | "fullscreen" | "pages" | "columns" |
// "zoom50-at-last" | "zoom200-at-last"
// Reports the current page layout and whether presentation / windowed
// fullscreen is on. presentation/fullscreen toggle that mode first.
TempStr DisplayModeResultTemp(Str action, int* exitCodeOut) {
    str::Builder out;
    auto finish = [&](Str msg, int code) -> TempStr {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };

    if (len(gWindows) == 0) {
        return finish(StrL("NOTREADY no-window"), 2);
    }
    MainWindow* win = gWindows[0];
    if (!win || !win->IsDocLoaded() || !win->ctrl) {
        return finish(StrL("NOTREADY no-doc"), 2);
    }

    if (str::EqI(action, StrL("next-file-hint"))) {
        NotificationWnd* hint = GetNotificationForGroup(win, kNotifNextFileHint);
        if (hint && NotificationTab(hint) == win->CurrentTab()) {
            return finish(NotificationGetMessageTemp(hint), 0);
        }
        return finish({}, 0);
    }
    bool reportR2L = str::EqI(action, StrL("r2l"));
    // "pages": the pages shown, for stepping one page in facing view (#6487)
    if (str::EqI(action, StrL("pages"))) {
        DisplayModel* dm = win->AsFixed();
        if (!dm) {
            return finish(StrL("ERROR not-fixed-page"), 1);
        }
        out.Append(fmt("OK mode=%s step=%d current=%d shown=", DisplayModeToString(dm->GetDisplayMode()),
                       dm->GetFacingStepOne() ? 1 : 0, dm->CurrentPageNo()));
        bool first = true;
        for (int pageNo = 1; pageNo <= dm->PageCount(); pageNo++) {
            if (!dm->PageShown(pageNo)) {
                continue;
            }
            if (!first) {
                out.AppendChar(',');
            }
            out.Append(fmt("%d", pageNo));
            first = false;
        }
        return finish(StrL(""), 0);
    }
    // "columns": resolved multi-column layout state, for issue #4184
    if (str::EqI(action, StrL("columns"))) {
        DisplayModel* dm = win->AsFixed();
        if (!dm) {
            return finish(StrL("ERROR not-fixed-page"), 1);
        }
        int nContentBoxes = 0;
        for (int pageNo = 1; pageNo <= dm->PageCount(); pageNo++) {
            nContentBoxes += dm->GetPageInfo(pageNo)->contentBox.IsEmpty() ? 0 : 1;
        }
        out.Append(fmt("OK columns=%d automatic=%d configured=%d contentBoxes=%d shown=", dm->GetLayoutColumns(),
                       dm->GetAutomaticColumns() ? 1 : 0, dm->GetColumns(), nContentBoxes));
        bool first = true;
        for (int pageNo = 1; pageNo <= dm->PageCount(); pageNo++) {
            if (!dm->PageShown(pageNo)) {
                continue;
            }
            if (!first) {
                out.AppendChar(',');
            }
            out.Append(fmt("%d", pageNo));
            first = false;
        }
        return finish(StrL(""), 0);
    }
    // "zoom50-at-last": 50% (or 200%) around the middle of the last page shown,
    // like Ctrl + wheel with the mouse over it (#4184)
    bool zoomOutAtLast = str::EqI(action, StrL("zoom50-at-last"));
    if (zoomOutAtLast || str::EqI(action, StrL("zoom200-at-last"))) {
        DisplayModel* dm = win->AsFixed();
        if (!dm) {
            return finish(StrL("ERROR not-fixed-page"), 1);
        }
        int last = 0;
        for (int pageNo = 1; pageNo <= dm->PageCount(); pageNo++) {
            last = dm->PageShown(pageNo) ? pageNo : last;
        }
        if (last == 0) {
            return finish(StrL("ERROR no-page-shown"), 1);
        }
        Rect r = dm->GetPageInfo(last)->pageOnScreen;
        Point pt(r.x + (r.dx / 2), r.y + (r.dy / 2));
        dm->SetZoomVirtual(zoomOutAtLast ? 50.f : 200.f, &pt);
        return finish(fmt("OK page=%d", last), 0);
    }
    if (str::EqI(action, StrL("zoom-real"))) {
        return finish(fmt("OK zoomReal=%g", win->ctrl->GetZoomVirtual(true)), 0);
    }
    if (len(action) == 0 || str::EqI(action, StrL("get")) || reportR2L) {
        // report only
    } else if (str::EqI(action, StrL("presentation"))) {
        ControlTogglePresentation(win);
    } else if (str::EqI(action, StrL("fullscreen"))) {
        ControlToggleFullScreen(win);
    } else {
        return finish(fmt("ERROR unknown-action action=%s", action), 1);
    }

    if (reportR2L) {
        DisplayModel* dm = win->AsFixed();
        if (!dm) {
            return finish(StrL("ERROR not-fixed-page"), 1);
        }
        AppCommandCtx ctx = NewAppCommandCtx(win);
        bool available =
            GetCommandVisibility(CmdToggleMangaMode, ctx, CommandSurface::Palette) == CommandVisibility::Show;
        return finish(fmt("OK r2l=%d available=%d", dm->GetDisplayR2L() ? 1 : 0, available ? 1 : 0), 0);
    }

    Str mode = DisplayModeToString(win->ctrl->GetDisplayMode());
    Str zoomLabel;
    ZoomToString(&zoomLabel, win->ctrl->GetZoomVirtual(false), nullptr);
    TempStr res = fmt("OK mode=%s presentation=%d fullscreen=%d zoom=%s", mode, win->InPresentation() ? 1 : 0,
                      win->IsFullScreen() ? 1 : 0, zoomLabel);
    str::Free(zoomLabel);
    return finish(res, 0);
}

#endif // !OS_WASM
