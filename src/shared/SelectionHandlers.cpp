/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Sends selected text with GET, POST, or a browser-submitted POST form.
#ifdef SUMATRA_NG
#include "gui/GpuiBridge.h"
#else
#include "base/Base.h"
#include "base/AutoWin.h"
#endif
#include "base/File.h"
#include "base/JsonParser.h"
#include "base/Http.h"
#include "base/Win.h"
#include "base/Launch.h"
#include "base/UITask.h"

#include "gui/UIModels.h"
#ifndef SUMATRA_NG
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#endif

#include "Settings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "AppSettings.h"
#include "AppTools.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Notifications.h"
#include "Translations.h"
#include "TextSelection.h"
#include "Selection.h"
#include "SelectionHandlers.h"
#if OS_WASM
#include "gui/WasmBridge.h"
#endif

constexpr const char* kUserLangStr = "${userlang}";
constexpr const char* kSelectionStr = "${selection}";
constexpr const char* kSelectionJsonStr = "${selectionjson}";
constexpr const char* kSelectionFileStr = "${selectionfile}";
constexpr const char* kSelectionPositionStr = "${selectionposition}";

// how much of the response body to show in the notification. The point is to
// tell the user whether it worked and why not, not to render the result
constexpr int kMaxResponseInNotification = 300;

// Parses the Method setting. See SelectionSendMethod in the header.
SelectionSendMethod ParseSelectionSendMethod(Str s) {
    if (str::EqI(s, StrL("POST"))) {
        return SelectionSendMethod::Post;
    }
    if (str::EqI(s, StrL("POST-VIA-BROWSER"))) {
        return SelectionSendMethod::PostViaBrowser;
    }
    // unset, "GET", or a typo: behave the way handlers did before Method existed
    return SelectionSendMethod::Get;
}

// Writes the selection to a temp file and returns its path, so a handler can
// hand arbitrarily long text to an external program without going near a
// command-line length limit. Returns empty on failure.
static TempStr WriteSelectionToTempFileTemp(Str selection, Str ext) {
    TempStr dir = GetTempDirPathTemp();
    if (str::IsEmptyOrWhiteSpace(dir)) {
        return {};
    }
    // include the pid so two instances don't fight over the same file
    TempStr name = fmt("SumatraPDF-selection-%llu%s", GetCurrProcessId(), ext);
    TempStr path = path::JoinTemp(dir, name);
    if (!file::WriteFile(path, selection)) {
        return {};
    }
    return path;
}

// Expands ${selection}, ${selectionjson}, ${selectionfile}, ${userlang} and
// ${selectionPosition} in `pattern`. `urlEncodeSelection` picks how ${selection}
// is escaped: URL encoding for a URL, none for a request body. When
// URL-encoding, `budget` caps the encoded length and *didTruncateOut says
// whether it didn't all fit. `tab` is needed for ${selectionPosition}.
TempStr ExpandSelectionVarsTemp(Str pattern, Str selection, bool urlEncodeSelection, int budget, bool* didTruncateOut,
                                WindowTab* tab) {
    if (didTruncateOut) {
        *didTruncateOut = false;
    }
    Str lang = trans::GetCurrentLangCode();
    TempStr res = str::ReplaceNoCaseTemp(pattern, Str(kUserLangStr), lang);

    // do the file, json and position forms first: they must not be affected by
    // whatever escaping ${selection} uses
    if (str::ContainsI(res, Str(kSelectionFileStr))) {
        TempStr path = WriteSelectionToTempFileTemp(selection, StrL(".txt"));
        res = str::ReplaceNoCaseTemp(res, Str(kSelectionFileStr), path);
    }
    if (str::ContainsI(res, Str(kSelectionJsonStr))) {
        res = str::ReplaceNoCaseTemp(res, Str(kSelectionJsonStr), json::EscapeStrTemp(selection));
    }
    if (str::ContainsI(res, Str(kSelectionPositionStr))) {
        res = str::ReplaceNoCaseTemp(res, Str(kSelectionPositionStr), FormatSelectionPositionTemp(tab));
    }

    if (urlEncodeSelection) {
        int b = budget > 0 ? budget : (kMaxUrlEncodedLen - len(res));
        TempStr enc = URLEncodeMayTruncateTemp(selection, b, didTruncateOut);
        return str::ReplaceNoCaseTemp(res, Str(kSelectionStr), enc);
    }
    return str::ReplaceNoCaseTemp(res, Str(kSelectionStr), selection);
}

static void ShowSelectionHandlerNotification(WindowTab* tab, Str msg, bool isWarning) {
    if (!tab || !tab->win) {
        return;
    }
    NotificationCreateArgs args;
    SetNotifWindow(args, tab->win);
    args.tab = tab;
    args.warning = isWarning;
    args.timeoutMs = isWarning ? 8000 : 4000;
    args.msg = msg;
    // the message can embed the handler's HTTP response, so no tip markup
    args.plainText = true;
    ShowNotification(args);
}

//--- Method = POST (WinHTTP)

struct PostRequest {
    // captured on the ui thread; the worker must not touch tab/win
    Str url;
    Str body;
    Str contentType;
    Str headers;
    WindowTab* tab = nullptr;
    u64 tabLifetimeId = 0;

    // filled in by the worker
    uint statusCode = 0;
    uint winErr = 0;
    Str response;
};

static void FreePostRequest(PostRequest* req) {
    str::Free(req->url);
    str::Free(req->body);
    str::Free(req->contentType);
    str::Free(req->headers);
    str::Free(req->response);
    delete req;
}

// Reports the result back on the ui thread. Deliberately terse: this is a
// "did it work" channel, not a viewer.
static void PostRequestFinished(PostRequest* req) {
    if (!IsWindowTabValid(req->tab) || req->tab->lifetimeId != req->tabLifetimeId) {
        FreePostRequest(req);
        return;
    }
    bool ok = req->statusCode >= 200 && req->statusCode < 300;
    TempStr msg;
    if (req->winErr != 0 && OS_WASM) {
        // a page may only POST to a server that allows its origin (CORS)
        msg =
            Tr("Sending selection failed: the server doesn't accept requests from web pages (CORS). Use Method = "
               "POST-VIA-BROWSER");
    } else if (req->winErr != 0) {
        msg = fmt(Tr("Sending selection failed (error %d)").s, (int)req->winErr);
    } else if (ok) {
        msg = fmt(Tr("Sent selection (HTTP %d)").s, (int)req->statusCode);
    } else {
        msg = fmt(Tr("Sending selection failed (HTTP %d)").s, (int)req->statusCode);
    }
    if (len(req->response) > 0) {
        TempStr body = req->response;
        if (len(body) > kMaxResponseInNotification) {
            body = str::DupTemp(Str(body.s, kMaxResponseInNotification));
            body = str::JoinTemp(body, StrL("..."));
        }
        msg = str::JoinTemp(msg, StrL("\n"), body);
    }
    ShowSelectionHandlerNotification(req->tab, msg, !ok || req->winErr != 0);
    FreePostRequest(req);
}

static void PostRequestThread(PostRequest* req) {
    HttpRsp* rsp = HttpPostUrl(req->url, req->contentType, req->headers, req->body);
    req->statusCode = (uint)rsp->httpStatusCode;
    req->winErr = (uint)rsp->error;
    req->response = str::Dup(ToStr(rsp->data));
    delete rsp;
    auto fn = MkFunc0<PostRequest>(PostRequestFinished, req);
    if (!uitask::Post(fn, "SelectionHandlerPostFinished")) {
        FreePostRequest(req);
    }
}

#if OS_WASM
static void PostRequestWasmDone(PostRequest* req, gp::HttpAsyncResult result) {
    gp::HttpRsp* rsp = result.response;
    req->statusCode = rsp ? (uint)rsp->status : 0;
    req->winErr = result.ok ? 0 : 1;
    if (rsp && rsp->body.len > 0) {
        req->response = str::Dup(Str((char*)rsp->body.els, rsp->body.len));
    }
    PostRequestFinished(req);
}

static void PostRequestWasm(PostRequest* req) {
    Vec<gp::HttpHeader> headers;
    gp::HttpHeader contentType{GStrL("Content-Type"), ToGpui(req->contentType)};
    VecAppend(headers, contentType);

    TempStr normalized = HttpNormalizeHeadersTemp(req->headers);
    StrVec lines;
    Split(&lines, normalized, StrL("\n"), true);
    for (Str line : lines) {
        Str trimmed = str::DupTemp(line);
        str::TrimWSInPlace(trimmed, str::TrimOpt::Both);
        int colon = str::IndexOfChar(trimmed, ':');
        if (colon <= 0) {
            continue;
        }
        Str name(trimmed.s, colon);
        Str value(trimmed.s + colon + 1, len(trimmed) - colon - 1);
        str::TrimWSInPlace(name, str::TrimOpt::Both);
        str::TrimWSInPlace(value, str::TrimOpt::Both);
        gp::HttpHeader header{ToGpui(name), ToGpui(value)};
        VecAppend(headers, header);
    }

    gp::HttpReq greq;
    greq.url = ToGpui(req->url);
    greq.method = GStrL("POST");
    greq.headers = headers.els;
    greq.nHeaders = len(headers);
    greq.body = ToGpui(req->body);
    bool started = gp::HttpSendAsync(greq, gp::MkFunc1<PostRequest, gp::HttpAsyncResult>(PostRequestWasmDone, req));
    VecReset(headers);
    if (!started) {
        req->winErr = 1;
        PostRequestFinished(req);
    }
}
#endif

// Runs a POST selection handler. Returns immediately; the request runs on a
// background thread and reports the outcome in a notification.
void SelectionHandlerPost(WindowTab* tab, Str url, Str bodyPattern, Str contentType, Str headers, Str selection) {
    auto* req = new PostRequest();
    req->tab = tab;
    req->tabLifetimeId = tab ? tab->lifetimeId : 0;
    req->url = str::Dup(url);
    // no Body given: send the selection as-is. That is the least surprising
    // thing for "just post my text somewhere", and pairs with the default
    // text/plain content type
    Str pattern = str::IsEmptyOrWhiteSpace(bodyPattern) ? Str(kSelectionStr) : bodyPattern;
    req->body = str::Dup(ExpandSelectionVarsTemp(pattern, selection, false, 0, nullptr, tab));
    Str ct = str::IsEmptyOrWhiteSpace(contentType) ? StrL("text/plain; charset=utf-8") : contentType;
    req->contentType = str::Dup(ct);
    req->headers = str::Dup(headers);

#if OS_WASM
    PostRequestWasm(req);
#else
    auto fn = MkFunc0<PostRequest>(PostRequestThread, req);
    RunAsync(fn, StrL("SelectionHandlerPost"));
#endif
}

//--- Method = POST-VIA-BROWSER (self-submitting html form)

static void HtmlAttrEscape(str::Builder& b, Str s) {
    const char* p = s.s;
    int n = len(s);
    for (int i = 0; i < n; i++) {
        char c = p[i];
        switch (c) {
            case '&':
                b.Append(StrL("&amp;"));
                break;
            case '<':
                b.Append(StrL("&lt;"));
                break;
            case '>':
                b.Append(StrL("&gt;"));
                break;
            case '"':
                b.Append(StrL("&quot;"));
                break;
            case '\'':
                b.Append(StrL("&#39;"));
                break;
            // a literal newline inside an attribute value does survive, but
            // only because browsers are lenient about it - be explicit
            case '\n':
                b.Append(StrL("&#10;"));
                break;
            case '\r':
                b.Append(StrL("&#13;"));
                break;
            default:
                b.AppendChar(c);
        }
    }
}

// Runs a POST-VIA-BROWSER selection handler by writing a temp html page with an
// auto-submitting form and opening it in the default browser.
void SelectionHandlerPostViaBrowser(WindowTab* tab, Str url, Str bodyPattern, Str selection) {
    // The body is a form-encoded template, e.g. "text=${selection}&lang=${userlang}".
    // Split it *before* substituting so a selection containing & or = can't
    // invent extra form fields.
    Str pattern = str::IsEmptyOrWhiteSpace(bodyPattern) ? StrL("text=${selection}") : bodyPattern;

    str::Builder html;
    html.Append(StrL("<!doctype html><html><head><meta charset=\"utf-8\"><title>SumatraPDF</title></head>\n"));
    html.Append(
        StrL("<body onload=\"document.forms[0].submit()\">\n<form method=\"post\" accept-charset=\"utf-8\" action=\""));
    HtmlAttrEscape(html, url);
    html.Append(StrL("\">\n"));

    StrVec fields;
    Split(&fields, pattern, StrL("&"), true);
    for (Str field : fields) {
        TempStr name = str::DupTemp(field);
        TempStr valuePattern = StrL("");
        int idx = str::IndexOfChar(name, '=');
        if (idx >= 0) {
            valuePattern = str::DupTemp(Str(name.s + idx + 1, len(name) - idx - 1));
            name = str::DupTemp(Str(name.s, idx));
        }
        if (str::IsEmptyOrWhiteSpace(name)) {
            continue;
        }
        TempStr value = ExpandSelectionVarsTemp(valuePattern, selection, false, 0, nullptr, tab);
        html.Append(StrL(R"(<input type="hidden" name=")"));
        HtmlAttrEscape(html, name);
        html.Append(StrL("\" value=\""));
        HtmlAttrEscape(html, value);
        html.Append(StrL("\">\n"));
    }
    html.Append(StrL("</form>\n<noscript><button type=\"submit\">Continue</button></noscript>\n</body></html>\n"));

    TempStr dir = GetTempDirPathTemp();
    if (str::IsEmptyOrWhiteSpace(dir)) {
        ShowSelectionHandlerNotification(tab, Tr("Couldn't create a temporary file"), true);
        return;
    }
    TempStr name = fmt("SumatraPDF-post-%llu.html", GetCurrProcessId());
    TempStr path = path::JoinTemp(dir, name);
    if (!file::WriteFile(path, ToStr(html))) {
        ShowSelectionHandlerNotification(tab, Tr("Couldn't create a temporary file"), true);
        return;
    }
#if OS_WASM
    // a MEMFS file isn't something the browser can open by path; it gets the
    // page as a blob in a new tab, and the form posts from there
    if (!WasmOpenHtmlFile(path)) {
        ShowSelectionHandlerNotification(tab, Tr("Couldn't open a browser tab, it may have been blocked"), true);
    }
#else
    // the file stays behind after the browser reads it; it's overwritten on the
    // next use and lives in the temp directory, which the system cleans up
    LaunchFileShell(path, Str(), StrL("open"));
#endif
}
