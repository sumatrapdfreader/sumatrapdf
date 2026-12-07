/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

// A PDF's JavaScript runs on whichever thread loads, renders or edits the
// document, with engine locks held, so nothing is shown from inside the
// script. Events are queued and shown one at a time from the UI thread; an
// app.alert() gets the answer Acrobat gives when its box is dismissed.
//
// What a document can make us do is limited:
//   - app.alert() shows a plain-text message box (never notification markup,
//     which would turn the document's text into command links)
//   - app.launchURL() and doc.mailDoc() ask first, showing the url, and then
//     go through SumatraLaunchBrowser and its allowed link protocols
//   - doc.print() and app.execMenuItem() run only commands that open a dialog
//     or move between pages; a document can't close itself or quit the app
//   - each document gets at most kMaxEventsPerDoc boxes and commands, so a
//     script can't lock the user out with an endless series of alerts
//   - events of documents never shown in a tab (thumbnails, background
//     loads) wait in a small queue and are dropped when it fills up

#include "base/Base.h"
#include "base/File.h"
#include "base/UITask.h"
#include "base/GuessFileType.h"

#include "gui/UIModels.h"
#include "Settings.h"
#include "Translations.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Commands.h"
#include "PdfScriptEvents.h"

constexpr int kMaxQueuedEvents = 16;
constexpr int kMaxEventsPerDoc = 5;

struct QueuedScriptEvent {
    PdfScriptEventKind kind = PdfScriptEventKind::Alert;
    EngineBase* engine = nullptr; // identity only, never dereferenced
    Str title;
    Str message;
    Str url;
    ~QueuedScriptEvent() {
        str::Free(title);
        str::Free(message);
        str::Free(url);
    }
};

struct EngineEventCount {
    EngineBase* engine = nullptr;
    int n = 0;
};

static Mutex gQueueMutex;
static Vec<QueuedScriptEvent*> gQueue; // guarded by gQueueMutex
static int gDropped = 0;               // guarded by gQueueMutex

// UI thread only
static Vec<EngineEventCount> gCounts;
static bool gBoxOpen = false;
// for tests
static int gShown = 0;
static int gRan = 0;
static int gIgnored = 0;
static Str gLastText;

static void DrainScriptEvents();

static void PostDrain() {
    uitask::Post(MkFunc0Void(DrainScriptEvents), "PdfScriptEvents");
}

static void OnScriptEvent(const PdfScriptEvent& ev) {
    auto* q = new QueuedScriptEvent();
    q->kind = ev.kind;
    q->engine = ev.engine;
    q->title = str::Dup(ev.title);
    q->message = str::Dup(ev.message);
    q->url = str::Dup(ev.url);
    logf("PdfScriptEvent: kind %d '%s' '%s'\n", (int)ev.kind, ev.message, ev.url);
    {
        ScopedMutex lock(&gQueueMutex);
        if (len(gQueue) >= kMaxQueuedEvents) {
            // the oldest is the likeliest to belong to a document never shown
            delete gQueue[0];
            VecRemoveAt(gQueue, 0);
            gDropped++;
        }
        VecAppend(gQueue, q);
    }
    PostDrain();
}

void PdfScriptEventsInit() {
    EngineMupdfSetScriptEventHandler(OnScriptEvent);
}

static MainWindow* FindWindowForEngine(EngineBase* engine, WindowTab** tabOut) {
    for (MainWindow* win : gWindows) {
        if (!IsMainWindowValidAndNotClosing(win)) {
            continue;
        }
        for (WindowTab* tab : win->Tabs()) {
            if (tab->GetEngine() == engine) {
                *tabOut = tab;
                return win;
            }
        }
    }
    return nullptr;
}

static EngineEventCount* CountFor(EngineBase* engine) {
    for (EngineEventCount& c : gCounts) {
        if (c.engine == engine) {
            return &c;
        }
    }
    VecAppend(gCounts, EngineEventCount{engine, 0});
    return &VecLast(gCounts);
}

void PdfScriptEventsDocShown(MainWindow* win) {
    if (!win || !win->CurrentTab()) {
        return;
    }
    // a new document may reuse a closed one's engine address: start its budget over
    EngineBase* engine = win->CurrentTab()->GetEngine();
    if (!engine) {
        return;
    }
    for (int i = 0; i < len(gCounts); i++) {
        if (gCounts[i].engine == engine) {
            VecRemoveAt(gCounts, i);
            break;
        }
    }
    PostDrain();
}

TempStr PdfScriptEventsStateTemp() {
    int pending = 0;
    int dropped = 0;
    {
        ScopedMutex lock(&gQueueMutex);
        pending = len(gQueue);
        dropped = gDropped;
    }
    TempStr last = str::ReplaceTemp(gLastText, StrL("\n"), StrL("|"));
    return fmt("pdfScriptEvents shown=%d ran=%d ignored=%d pending=%d dropped=%d last=%s\n", gShown, gRan, gIgnored,
               pending, dropped, last);
}

// app.execMenuItem() names (Acrobat's) we honor
static int MenuItemCommand(Str item) {
    static const struct {
        const char* item;
        int cmdId;
    } kItems[] = {
        {"Print", CmdPrint},           {"SaveAs", CmdSaveAs},
        {"Find", CmdFindFirst},        {"FirstPage", CmdGoToFirstPage},
        {"LastPage", CmdGoToLastPage}, {"NextPage", CmdGoToNextPage},
        {"PrevPage", CmdGoToPrevPage},
    };
    for (auto& it : kItems) {
        if (str::Eq(item, Str(it.item))) {
            return it.cmdId;
        }
    }
    return 0;
}

struct ScriptBoxAnswer {
    Str url; // launched when the user says yes
};

static void OnScriptBoxAnswer(ScriptBoxAnswer* a, bool yes) {
    gBoxOpen = false;
    if (yes && len(a->url) > 0 && !SumatraLaunchBrowser(a->url)) {
        logf("PdfScriptEvent: not allowed to open '%s'\n", a->url);
    }
    str::Free(a->url);
    delete a;
    PostDrain();
}

static void ShowScriptBox(MainWindow* win, Str msg, Str caption, bool askYesNo, Str url) {
    str::ReplaceWithCopy(&gLastText, msg);
    auto* a = new ScriptBoxAnswer();
    a->url = str::Dup(url);
    gBoxOpen = true;
    gShown++;
    PdfScriptMsgBox(win, msg, caption, askYesNo, MkFunc1<ScriptBoxAnswer, bool>(OnScriptBoxAnswer, a));
}

// a box opened by an event closes before the next event is handled
static void HandleScriptEvent(MainWindow* win, WindowTab* tab, QueuedScriptEvent* ev) {
    int cmdId = 0;
    if (ev->kind == PdfScriptEventKind::Print) {
        // the print dialog is the confirmation
        cmdId = CmdPrint;
    } else if (ev->kind == PdfScriptEventKind::MenuItem) {
        cmdId = MenuItemCommand(ev->message);
        if (!cmdId) {
            gIgnored++;
            logf("PdfScriptEvent: app.execMenuItem('%s') not supported\n", ev->message);
            return;
        }
    }
    // a command acts on the current document: don't print another one
    if (cmdId && win->CurrentTab() != tab) {
        gIgnored++;
        return;
    }
    EngineEventCount* count = CountFor(ev->engine);
    if (count->n >= kMaxEventsPerDoc) {
        gIgnored++;
        logf("PdfScriptEvent: too many events from '%s', ignoring\n", tab->filePath);
        return;
    }
    count->n++;
    if (cmdId) {
        gRan++;
        PdfScriptRunCommand(win, cmdId);
        return;
    }

    TempStr caption = path::GetBaseNameTemp(tab->filePath);
    switch (ev->kind) {
        case PdfScriptEventKind::Alert: {
            Str title = ev->title;
            // mupdf's default when the script passes none
            if (len(title) > 0 && !str::Eq(title, StrL("PDF alert"))) {
                caption = fmt("%s - %s", title, caption);
            }
            ShowScriptBox(win, ev->message, caption, false, {});
            break;
        }
        case PdfScriptEventKind::LaunchUrl: {
            TempStr msg = fmt(Tr("This document wants to open:\n%s\n\nOpen it?").s, ev->url);
            ShowScriptBox(win, msg, caption, true, ev->url);
            break;
        }
        case PdfScriptEventKind::MailDoc: {
            TempStr msg = fmt(Tr("This document wants to send an e-mail:\n%s\n\nOpen your e-mail program?").s, ev->url);
            ShowScriptBox(win, msg, caption, true, ev->url);
            break;
        }
        default:
            break;
    }
}

static void DrainScriptEvents() {
    while (!gBoxOpen) {
        QueuedScriptEvent* ev = nullptr;
        MainWindow* win = nullptr;
        WindowTab* tab = nullptr;
        {
            ScopedMutex lock(&gQueueMutex);
            // the first event whose document is in a tab; others wait for
            // PdfScriptEventsDocShown
            for (int i = 0; i < len(gQueue); i++) {
                win = FindWindowForEngine(gQueue[i]->engine, &tab);
                if (win) {
                    ev = gQueue[i];
                    VecRemoveAt(gQueue, i);
                    break;
                }
            }
        }
        if (!ev) {
            return;
        }
        HandleScriptEvent(win, tab, ev);
        delete ev;
    }
}
