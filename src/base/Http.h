/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

// what the Http* calls return: new'd, never null, the caller deletes it
struct HttpRsp {
    Str url;
    str::Builder data;
    DWORD error = (DWORD)-1;
    DWORD httpStatusCode = (DWORD)-1;
    // the request worked: no error and a status the call accepts (see each)
    bool ok = false;

    HttpRsp() = default;
    ~HttpRsp();
};

struct HttpProgress {
    i64 nDownloaded;
};

bool IsHttpRspOk(const HttpRsp*);

// maxBytes < 0: no limit. A longer body fails (ERROR_FILE_TOO_LARGE) rather
// than arriving cut short.
HttpRsp* HttpGet(Str url, i64 maxBytes = -1);
// cancel: set from another thread to stop the download between chunks
bool HttpGetToFile(Str url, Str destFilePath, const Func1<HttpProgress*>& cbProgress, i64 maxSize = -1,
                   AtomicBool* cancel = nullptr);

HttpRsp* HttpPostUrl(Str url, Str contentType, Str extraHeaders, Str body);
TempStr HttpNormalizeHeadersTemp(Str headers);

bool OnlineURLAllowed(Str url);
HttpRsp* HttpGetWithHeaders(Str url, Str extraHeaders);
HttpRsp* HttpDeleteWithHeaders(Str url, Str extraHeaders);
enum class HttpPostTarget {
    SumatraWeb,
    ConfiguredServer
};
// url as it can be logged: without the query for ConfiguredServer, whose uploads carry
// what the user typed (a description, an email)
Str HttpUrlForLog(Str url, HttpPostTarget target);
HttpRsp* HttpPostUrlNoRedirect(Str url, Str contentType, Str extraHeaders, Str body,
                               HttpPostTarget target = HttpPostTarget::SumatraWeb);
HttpRsp* HttpDownloadWithHeaders(Str url, Str extraHeaders, Str destPath);
#if !OS_WIN
TempStr HttpErrorMsgTemp(DWORD err);
#endif

// How much URL-encoded text we're willing to put in a URL. ShellExecuteW hands
// the URL to the browser as a command line, so the hard ceiling is
// CreateProcess's 32767 WCHARs; browsers give up well before that and each has
// its own limit, so stay comfortably below.
constexpr int kMaxUrlEncodedLen = 8192;

TempStr URLEncodeMayTruncateTemp(Str s, int maxEncodedLen = 0, bool* didTruncateOut = nullptr);

struct HttpStreamCallbacks {
    void* ctx;
    void (*onStatus)(void* ctx, int status);
    bool (*onData)(void* ctx, Str bytes);
};

struct HttpStreamCancel {
    HttpStreamCancel();
    ~HttpStreamCancel();
    HttpStreamCancel(const HttpStreamCancel&) = delete;
    HttpStreamCancel& operator=(const HttpStreamCancel&) = delete;
    void Cancel();
    bool IsCanceled();

  private:
    AtomicBool canceled = 0;
#if OS_WIN
    // signaled by Cancel(); HttpPostStream waits on it next to its request
    void* event = nullptr;
    friend bool HttpPostStream(Str, Str, Str, const HttpStreamCallbacks&, HttpStreamCancel&);
#endif
};

// Both callbacks run on the calling thread. Status precedes data, and returning
// false from onData stops the stream. The bytes are valid until onData returns.
bool HttpPostStream(Str url, Str headers, Str body, const HttpStreamCallbacks&, HttpStreamCancel&);
