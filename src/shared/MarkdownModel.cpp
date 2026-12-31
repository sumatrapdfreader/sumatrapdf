/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Dict.h"
#include "base/File.h"
#include "base/GuessFileType.h"
#include "base/Archive.h"
#include "base/JsonParser.h"
#include "base/UITask.h"
#include "gui/UIModels.h"
#include "gui/BrowserView.h"

#include "Settings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "DocProperties.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "AppSettings.h"

#include "SumatraPDF.h"
#include "EmbeddedResources.h"
#include "MarkdownToc.h"
#include "FileThumbnails.h"
#include "PagePosition.h"
#include "MarkdownModel.h"
#include "Cli.h"
#include "ReadAloud.h"
#include "SumatraConfig.h"
#include "Translations.h"

constexpr const char* kMdVirtualHost = SUMATRA_MARKDOWN_HOST;
constexpr int kMdVirtualHostLen = LenL(SUMATRA_MARKDOWN_HOST);

// The url without its ?query / #fragment. Unlike url::GetFullPathTemp() this
// does not percent-decode: a virtual url stays encoded end to end, so a file
// named "C#1.md" isn't read as page "C" plus fragment "1.html" (issue #6140).
static TempStr UrlPathTemp(Str url) {
    if (len(url) == 0) {
        return {};
    }
    TempStr path = str::DupTemp(url);
    str::TransCharsInPlace(path, StrL("#?"), StrL("\0\0"));
    path.len = len(path.s);
    return path;
}

static bool IsMarkdownVirtualHostUrl(Str url) {
    if (len(url) == 0) {
        return false;
    }
    if (str::StartsWith(url, Str(kMdVirtualHost))) {
        return true;
    }
    TempStr plain = UrlPathTemp(url);
    return plain && str::StartsWith(plain, Str(kMdVirtualHost));
}

// Virtual-host pages use an https:// scheme but are served in-app via WebView2.
static bool IsMarkdownExternalUrl(Str url) {
    if (len(url) == 0 || IsMarkdownVirtualHostUrl(url)) {
        return false;
    }
    return IsExternalUrl(url);
}

static TempStr NormalizeMarkdownUrlTemp(Str url) {
    TempStr plainUrl = UrlPathTemp(url);
    if (len(plainUrl) == 0) {
        return {};
    }
    if (str::StartsWith(plainUrl, Str(kMdVirtualHost))) {
        return plainUrl;
    }
    return str::JoinTemp(Str(kMdVirtualHost), plainUrl);
}

// Keep the #fragment: UrlPathTemp() strips it for page lookup and state
// tracking, but the browser needs it to scroll to a heading within the page.
static TempStr MarkdownBrowserNavigationUrl(Str url) {
    str::TrimPrefix(url, Str(kMdVirtualHost));
    return str::DupTemp(url);
}

// Extensions the embedded browser can display on its own: the pages we render
// plus the web resources WebView2 renders natively. An extension-less link is a
// link to another page (VirtualUrlToFileTemp() resolves the name to a .md file).
static bool IsBrowserViewableExt(Str urlOrPath) {
    static SeqStrings exts =
        ".md\0.markdown\0.html\0.htm\0.xhtml\0.txt\0.css\0.js\0.json\0"
        ".svg\0.png\0.apng\0.jpg\0.jpeg\0.gif\0.bmp\0.webp\0.avif\0.ico\0";
    TempStr ext = path::GetExtTemp(urlOrPath);
    return len(ext) == 0 || SeqStrIndexIS(exts, ext) >= 0;
}

// "...#page=3" -> "page=3", url-decoded
static TempStr UrlFragmentTemp(Str url) {
    Str frag = str::SliceFromChar(url, '#');
    if (len(frag) < 2) {
        return {};
    }
    return url::DecodeTemp(Str(frag.s + 1, frag.len - 1));
}

// A decoded url path must stay inside the document's folder. WebView2 collapses
// "../" in urls but not an encoded "%2e%2e%5c", which decodes to "..\".
static bool IsRelPathInDir(Str rel) {
    auto isSep = [](char c) { return c == '/' || c == '\\'; };
    if (path::IsAbsolute(rel) || (len(rel) > 0 && isSep(rel.s[0]))) {
        return false;
    }
    // reject any ".." segment: "a\..\..\b"
    int segStart = 0;
    for (int i = 0; i <= len(rel); i++) {
        if (i < len(rel) && !isSep(rel.s[i])) {
            continue;
        }
        if (str::Eq(Str(rel.s + segStart, i - segStart), StrL(".."))) {
            return false;
        }
        segStart = i + 1;
    }
    return true;
}

static TempStr RelPathFromBaseTemp(Str filePath, Str baseDir) {
    TempStr normFile = path::NormalizeTemp(filePath);
    TempStr normBase = path::NormalizeTemp(baseDir);
    if (len(normBase) == 0 || !str::TrimPrefix(normFile, normBase)) {
        return path::GetBaseNameTemp(filePath);
    }
    Str rel = normFile;
    str::TrimAny(rel, "/\\");
    if (len(rel) == 0) {
        return path::GetBaseNameTemp(filePath);
    }
    return str::DupTemp(rel);
}

static void DestroyOwnedTocTree(TocTree* tree);

// State shared with the background TOC builder. Outlives the model: it holds
// copies of everything the worker needs, and `model` is nulled (under the lock)
// when the model is destroyed, so a build that finishes too late is harmless.
struct MarkdownTocBuildTask {
    Mutex lock;
    MarkdownModel* model = nullptr;
    StrVec pages;
    Str baseDir;
    bool isHtml = false;
    TocTree* tocTree = nullptr; // the result, owned until installed

    ~MarkdownTocBuildTask() {
        str::Free(baseDir);
        DestroyOwnedTocTree(tocTree);
    }
};

// Opens the document a link points at once we're out of the WebView2 callback.
// `model` is nulled when the model is destroyed, so
// a document closed before the task runs just drops the request.
struct MarkdownLaunchTask {
    MarkdownModel* model = nullptr;
    Str path; // owned
    Str dest; // owned

    ~MarkdownLaunchTask() {
        str::Free(path);
        str::Free(dest);
    }
};

static IPageDestination* NewMarkdownNamedDest(Arena* arena, Str url, int pageNo) {
    BrowserUrlType type = IsMarkdownExternalUrl(url) ? BrowserUrlType::External : BrowserUrlType::Internal;
    return NewBrowserDestination(arena, url, pageNo, type);
}

// ToC is built on a worker that can outlive the model, so it has its own arena
static void DestroyOwnedTocTree(TocTree* tree) {
    if (!tree) {
        return;
    }
    Arena* a = tree->arena;
    DestroyTocTree(tree);
    ArenaDelete(a);
}

MarkdownModel::MarkdownModel(DocControllerCallback* cb) : BrowserDocController(cb) {
    poolAlloc = ArenaNew();
}

MarkdownModel::~MarkdownModel() {
    if (tocBuildTask) {
        // a build may still be running; tell it there's nobody to deliver to
        ScopedMutex scope(&tocBuildTask->lock);
        tocBuildTask->model = nullptr;
        tocBuildTask = nullptr;
    }
    if (launchTask) {
        // a queued open has nobody to ask about the document anymore
        launchTask->model = nullptr;
        launchTask = nullptr;
    }
    CloseBrowser();
    DeleteVecMembers(readPages);
    str::Free(translationKey);
    SafeEngineRelease(&readSource);
    delete archive;
    DestroyOwnedTocTree(tocTree);
    ArenaDelete(poolAlloc);
    str::Free(fileName);
    str::Free(baseDir);
}

Str MarkdownModel::GetFilePath() const {
    return fileName;
}

Str MarkdownModel::GetDefaultFileExt() const {
    if (archive) return StrL(".mdz");
    return isHtml ? StrL(".html") : StrL(".md");
}

TempStr MarkdownModel::GetPropertyTemp(DocProp prop) {
    if (prop == DocProp::Title) {
        return path::GetBaseNameTemp(fileName);
    }
    return {};
}

// the TOC is also built on a background thread, which has no model to ask, so
// this takes the two fields it needs instead of being a method
static TempStr FileToVirtualUrlTemp(Str filePath, Str baseDir, bool isHtml) {
    if (len(filePath) == 0) {
        return {};
    }
    TempStr rel = RelPathFromBaseTemp(filePath, baseDir);
    if (len(rel) == 0) {
        rel = path::GetBaseNameTemp(filePath);
    }
    rel = str::ReplaceTemp(rel, StrL("\\"), StrL("/"));
    // percent-encode the name: a space, '#', '%' or non-ASCII in it must not be
    // read back as url syntax (issue #6140). '.' stays literal, so the extension
    // below is still trimmed by length.
    rel = url::EncodePathTemp(rel);
    if (isHtml) {
        // .html files are served raw, so keep their real name/extension
        return fmt("%s%s", Str(kMdVirtualHost, kMdVirtualHostLen), rel);
    }
    Str relStr = rel;
    if (str::EndsWithI(relStr, StrL(".markdown"))) {
        relStr.len -= 9;
    } else if (str::EndsWithI(relStr, StrL(".md"))) {
        relStr.len -= 3;
    }
    return fmt("%s%s.html", Str(kMdVirtualHost, kMdVirtualHostLen), relStr);
}

TempStr MarkdownModel::FileToVirtualUrlTemp(Str filePath) const {
    if (readSource || archive) {
        return str::DupTemp(filePath);
    }
    return ::FileToVirtualUrlTemp(filePath, baseDir, isHtml);
}

TempStr MarkdownModel::VirtualUrlToFileTemp(Str url) const {
    if (readSource || archive) {
        return NormalizeMarkdownUrlTemp(url);
    }
    if (len(url) == 0 || !str::TrimPrefix(url, Str(kMdVirtualHost))) {
        return {};
    }
    Str pathPart = url;
    Str fragment = str::SliceFromChar(pathPart, '#');
    if (fragment) {
        pathPart = Str(pathPart.s, (int)(fragment.s - pathPart.s));
    }
    // url path -> file path: decode first, a '/' or '\' can't be in a file name
    TempStr rel = str::ReplaceTemp(url::DecodeTemp(pathPart), StrL("/"), StrL(kPathSep));
    if (!IsRelPathInDir(rel)) {
        return {};
    }
    if (isHtml) {
        // page urls keep their real name; images/links resolve against baseDir too
        return path::JoinTemp(baseDir, rel);
    }
    if (str::EndsWithI(rel, StrL(".html"))) {
        // a page url made by FileToVirtualUrlTemp(): <name>.html for <name>.md
        rel.len -= 5;
    } else {
        // a file referenced by its real name: an image, a raw link to
        // another .md file etc.
        TempStr direct = path::JoinTemp(baseDir, rel);
        if (pages.Find(direct) >= 0 || file::Exists(direct)) {
            return direct;
        }
        // fall through: possibly an extension-less link to a page
    }
    TempStr mdPath = path::JoinTemp(baseDir, Str(str::JoinTemp(rel, StrL(".md"))));
    if (pages.Find(mdPath) >= 0) {
        return mdPath;
    }
    TempStr mdownPath = path::JoinTemp(baseDir, Str(str::JoinTemp(rel, StrL(".markdown"))));
    if (pages.Find(mdownPath) >= 0) {
        return mdownPath;
    }
    return mdPath;
}

void MarkdownModel::FindAllPages(Str term, bool matchCase, bool wholeWord, int gen) {
    if (!docView) {
        return;
    }
    StrVec urls;
    for (Str page : pages) {
        urls.Append(FileToVirtualUrlTemp(page));
    }
    BrowserViewFindAllPages(docView, urls, term, matchCase, wholeWord, gen);
}

// navigate to pageNo and, once it has loaded, highlight term there and make
// its idx-th match current (see OnDocumentComplete)
// The path a link points at when it's a file the browser view can't show itself
// (a .pdf, .epub, an archive, ...), or {} when the link stays in the view.
// Unlike VirtualUrlToFileTemp() this doesn't fall back to page lookups, so a
// link to a file that doesn't exist still resolves (and reports an error).
TempStr MarkdownModel::LinkedDocPathTemp(Str url) const {
    if (len(url) == 0 || IsMarkdownExternalUrl(url)) {
        return {};
    }
    // WebView2 reports an in-document url with the virtual host already stripped
    // ("sub/doc.pdf"), a TOC destination carries it; normalize to have it
    TempStr urlPath = NormalizeMarkdownUrlTemp(url);
    if (len(urlPath) == 0 || !str::TrimPrefix(urlPath, Str(kMdVirtualHost)) || IsBrowserViewableExt(urlPath)) {
        return {};
    }
    TempStr rel = str::ReplaceTemp(url::DecodeTemp(urlPath), StrL("/"), StrL(kPathSep));
    if (!IsRelPathInDir(rel)) {
        return {};
    }
    return path::NormalizeTemp(path::JoinTemp(baseDir, rel));
}

// Runs on the UI thread, from the message loop.
static void MarkdownLaunchDoc(MarkdownLaunchTask* task) {
    AutoDelete<MarkdownLaunchTask> delTask(task);
    MarkdownModel* mm = task->model;
    if (!mm) {
        return;
    }
    mm->launchTask = nullptr;
    if (!mm->cb) {
        return;
    }
    // a fragment is the destination to scroll to in the opened document, the
    // same way LinkHandler::LaunchURL() treats one on a file:// url
    auto* dest = new PageDestinationFile(task->path, task->dest);
    mm->cb->GotoLink(dest);
    delete dest;
}

// A relative link can point at a document rather than at a page of this one, e.g.
// [the manual](./manual.pdf). Let the app open it (in a tab for the formats we
// support, in the shell otherwise) instead of navigating the document webview to
// it, which would render the raw bytes as HTML (discussion #5924).
//
// Deferred to a uitask: opening the document selects a new tab, which tears this
// model's webview down, and we may be called from inside one of its callbacks.
bool MarkdownModel::OpenLinkedDocument(Str url) {
    if (readSource || archive) {
        return false;
    }
    if (!cb) {
        return false;
    }
    TempStr filePath = LinkedDocPathTemp(url);
    if (len(filePath) == 0) {
        return false;
    }
    if (launchTask) {
        // an open is already queued (link clicked twice): the first one wins
        return true;
    }
    auto* task = new MarkdownLaunchTask;
    task->model = this;
    task->path = str::Dup(filePath);
    task->dest = str::Dup(UrlFragmentTemp(url));
    launchTask = task;
    auto fn = MkFunc0(MarkdownLaunchDoc, task);
    uitask::Post(fn, "MarkdownLaunchDoc");
    return true;
}

bool MarkdownModel::DisplayPage(Str pageUrl) {
    if (len(pageUrl) == 0) {
        return false;
    }
    pageUrl = str::DupTemp(pageUrl);
    if ((readSource || archive) && pages.Find(NormalizeMarkdownUrlTemp(pageUrl)) < 0) {
        return false;
    }
    if (IsMarkdownExternalUrl(pageUrl)) {
        if (cb) {
            auto* item = NewBrowserTocItem(nullptr, {}, 1, pageUrl, BrowserUrlType::External);
            cb->GotoLink(item->dest);
            FreeTocItemRec(nullptr, item);
        }
        return false;
    }

    TempStr plainUrl = UrlPathTemp(pageUrl);
    int pageNo = pages.Find(VirtualUrlToFileTemp(plainUrl)) + 1;
    if (pageNo < 1) {
        pageNo = currentPageNo;
    }

    skipNextBeforeNavigateScrollSave = true;
    str::ReplaceWithCopy(&currentPageUrl, plainUrl);
    currentPageNo = pageNo;
    if (docView) {
        Str navUrl = MarkdownBrowserNavigationUrl(pageUrl);
        BrowserViewNavigate(docView, navUrl);
    }
    return true;
}

void MarkdownModel::GoToPage(int pageNo, bool /*addNavPoint*/) {
    if (!ValidPageNo(pageNo)) {
        return;
    }
    if (pageNo == currentPageNo && len(currentPageUrl) > 0) {
        DisplayPage(currentPageUrl);
        return;
    }
    TempStr url = FileToVirtualUrlTemp(pages[pageNo - 1]);
    DisplayPage(url);
}

MarkdownModel* MarkdownModel::AsMarkdown() {
    return this;
}

Str MarkdownModel::BrowserVirtualHost() const {
    return Str(kMdVirtualHost);
}

TempStr MarkdownModel::NormalizeScrollUrlTemp(Str url) const {
    return UrlPathTemp(url);
}

TempStr MarkdownModel::ScrollUrlForPageTemp(int pageNo) const {
    return FileToVirtualUrlTemp(pages[pageNo - 1]);
}

bool MarkdownModel::OnBeforeNavigate(Str url, bool newWindow) {
    if (readSource) {
        Str dest = NormalizeMarkdownUrlTemp(url);
        str::TrimPrefix(dest, Str(kMdVirtualHost));
        if (str::StartsWith(dest, StrL("source-"))) {
            ScopedMutex scope(&docAccess);
            auto* p = LoadedReadPage(currentPageNo);
            if (p) {
                for (auto& b : p->blocks) {
                    if (str::Eq(dest, fmt("source-%d-%d", p->pageNo, b.index)) && !b.box.IsEmpty()) {
                        PostReadModeJump(readSourceTabId, readSource, p->pageNo, b.box);
                        break;
                    }
                }
            }
            return false;
        }
    }
    if ((readSource || archive) && pages.Find(NormalizeMarkdownUrlTemp(url)) < 0) {
        return false;
    }
    if (skipNextBeforeNavigateScrollSave) {
        skipNextBeforeNavigateScrollSave = false;
    } else {
        SaveHtmlScrollPos();
    }
    if (cb) {
        cb->FocusFrame(false);
    }
    // external links go to the OS browser / link handler — never navigate the
    // document webview off-document (issue #5920)
    if (IsMarkdownExternalUrl(url)) {
        if (url && cb) {
            auto* item = NewBrowserTocItem(nullptr, {}, 1, url, BrowserUrlType::External);
            cb->GotoLink(item->dest);
            FreeTocItemRec(nullptr, item);
        }
        return false;
    }
    // a link to a document (.pdf, .epub, ...) opens in the app, not in the view
    if (OpenLinkedDocument(url)) {
        return false;
    }
    // new-window request for an in-document URL: navigate in place
    if (newWindow) {
        TempStr plainUrl = NormalizeMarkdownUrlTemp(url);
        if (plainUrl) {
            DisplayPage(plainUrl);
        }
        return false;
    }
    return true;
}

// a capture outlives its model when the tab closes first, so it only keeps the path
struct HtmlThumbnailCapture {
    Str filePath;
};

static void HtmlThumbnailCaptured(HtmlThumbnailCapture* d, Str png) {
    SetThumbnailFromImage(d->filePath, png);
    str::Free(d->filePath);
    delete d;
}

// the thumbnail is a picture of the loaded page, taken once, before the saved scroll position is restored
void MarkdownModel::MaybeCaptureThumbnail(Str filePath) {
    if (!isHtml || didCaptureThumbnail || !path::IsSame(filePath, pages[0])) {
        return;
    }
    didCaptureThumbnail = true;
    auto* d = new HtmlThumbnailCapture{str::Dup(filePath)};
    if (!BrowserViewCapturePng(docView, MkFunc1(HtmlThumbnailCaptured, d))) {
        str::Free(d->filePath);
        delete d;
    }
}

void MarkdownModel::OnDocumentComplete(Str url) {
    if (len(url) == 0) {
        return;
    }
    TempStr plainUrl = NormalizeMarkdownUrlTemp(url);
    if (isHtml && docView && IsMarkdownVirtualHostUrl(plainUrl)) {
        TempStr css = BrowserTypographyCssTemp(GetWebDocStyle(FileType::HTML));
        if (css) {
            BrowserViewEval(
                docView, fmt("(() => { const style = document.querySelector('style[data-sumatra-font]')"
                             " || document.createElement('style'); style.dataset.sumatraFont = '';"
                             " style.textContent = \"%s\"; if (!style.isConnected) document.head.append(style); })()",
                             json::EscapeStrTemp(css)));
        }
    }
    TempStr filePath = VirtualUrlToFileTemp(plainUrl);
    MaybeCaptureThumbnail(filePath);
    int pageNo = pages.Find(filePath) + 1;
    if (pageNo < 1) {
        pageNo = currentPageNo;
    }
    currentPageNo = pageNo;
    str::ReplaceWithCopy(&currentPageUrl, plainUrl);
    // Keep GetFilePath() on the currently shown .md (folder multi-file model).
    if (!readSource && !archive && ValidPageNo(pageNo)) {
        str::ReplaceWithCopy(&this->fileName, pages[pageNo - 1]);
    }

    // a heading fragment is the destination; don't overwrite it with a
    // previously saved scroll (often 0 from the initial page load)
    if (UrlFragmentTemp(url)) {
        restoreHtmlScrollPos = false;
    } else if (GetSavedHtmlScrollPosForUrl(plainUrl, &htmlScrollPos)) {
        restoreHtmlScrollPos = true;
    }
    if (readSource && language != Language::Original && !translationRequest) {
        QueueReadTranslation(readerTabId);
    }
    FinishDocumentLoad(pageNo);
}

static bool IsPageScriptUrl(Str url, Str name) {
    return str::EqI(url, name) || (str::EndsWithI(url, name) && url.s[len(url) - len(name) - 1] == '/');
}

// scripts the page MarkdownToHtmlPage makes loads: pele for ```mermaid
// fences, microlighter and code-run.js for code blocks, temml and math-run.js
// for math
static Str PageScriptData(Str url) {
    Str embedded[] = {StrL(SUMATRA_MARKDOWN_PELE), StrL(SUMATRA_MARKDOWN_HIGHLIGHT), StrL(SUMATRA_MARKDOWN_TEMML),
                      StrL(SUMATRA_MARKDOWN_TEMML_CSS)};
    for (Str name : embedded) {
        if (!IsPageScriptUrl(url, name)) {
            continue;
        }
        int n = 0;
        u8* js = GetEmbeddedFileData(name, &n);
        Str res = (js && n > 0) ? str::Dup(Str((const char*)js, n)) : Str{};
        free(js);
        return res;
    }
    if (IsPageScriptUrl(url, StrL(SUMATRA_MARKDOWN_MERMAID))) {
        return str::Dup(MermaidRunJs());
    }
    if (IsPageScriptUrl(url, StrL(SUMATRA_MARKDOWN_CODE))) {
        return str::Dup(CodeRunJs());
    }
    if (IsPageScriptUrl(url, StrL(SUMATRA_MARKDOWN_MATH))) {
        return str::Dup(MathRunJs());
    }
    return {};
}

ReadModePage* MarkdownModel::LoadedReadPage(int pageNo) const {
    for (auto* p : readPages) {
        if (p->pageNo == pageNo) return p;
    }
    return nullptr;
}

Str MarkdownModel::ReadFigure(Str url) {
    str::TrimPrefix(url, Str(kMdVirtualHost));
    int page, index;
    if (!str::Parse(url, "figure-%d-%d.png%$", &page, &index).s) return {};
    auto* p = LoadedReadPage(page);
    if (!p) return {};
    for (auto& b : p->blocks) {
        if (b.index == index && b.picture) return RenderReadFigure(readSource, page, b.box);
    }
    return {};
}

// Treat provider replies as plain text, including Markdown punctuation,
// URLs, HTML and any embedded line breaks.
static void AppendReadText(str::Builder& out, Str text, bool sentences, bool quote = false) {
    text = str::NormalizeWSTemp(text);
    for (int i = 0; i < len(text);) {
        int start = i;
        int c = Utf8CodepointNext(text, i);
        if (c < 128 && strchr("\\*_[]\x60<>&~|#!()+-=.", c)) out.AppendChar('\\');
        out.Append(Str(text.s + start, i - start));
        if (!sentences || !IsReadAloudSentPunct(c)) continue;
        int next = ReadAloudAfterSentEnd(text, i);
        if (next <= 0 || next >= len(text)) continue;
        // Don't split decimals or an ellipsis in mid-word.
        if (c < 128 && text.s[next - 1] != ' ') continue;
        while (i < next && text.s[i] != ' ') {
            if (text.s[i] == ')' || text.s[i] == ']') out.AppendChar('\\');
            out.AppendChar(text.s[i++]);
        }
        out.Append(quote ? StrL("  \n> ") : StrL("  \n"));
        i = next;
    }
}

Str MarkdownModel::ReadPageTemp(int pageNo) {
    if (pageNo < 1 || pageNo > readSource->PageCount()) {
        return {};
    }
    auto* p = LoadedReadPage(pageNo);
    if (!p) {
        p = new ReadModePage();
        ExtractReadPage(readSource, pageNo, *p, running, len(readPages) == 0);
        VecAppend(readPages, p);
    }
    if (len(p->blocks) == 0) {
        return Tr("No text on this page. Try recognizing text in the original PDF.");
    }
    str::Builder out;
    if (p->suggestOcr) {
        out.Append(Tr("The text on this page may be unreliable. Try recognizing text in the original PDF."));
        out.Append(StrL("\n\n"));
    }
    if (language != Language::Original) {
        for (auto& b : p->blocks) {
            if (len(p->plain[b.index]) && !len(p->translated[b.index])) {
                out.Append(Tr("Translating this page..."));
                out.Append(StrL("\n\n"));
                break;
            }
        }
    }
    bool list = false;
    for (auto& b : p->blocks) {
        if (len(out)) out.Append(b.list && list ? StrL("\n") : StrL("\n\n"));
        list = b.list;
        Str reply = p->translated[b.index];
        bool translated = language != Language::Original && len(reply);
        if (b.picture) {
            out.Append(fmt("![](figure-%d-%d.png)", pageNo, b.index));
        } else if (translated && language == Language::Translated) {
            Str original = p->text[b.index];
            while (str::TrimPrefix(original, StrL("#"))) out.AppendChar('#');
            if (len(original) < len(p->text[b.index])) out.AppendChar(' ');
            if (b.list) out.Append(StrL("- "));
            AppendReadText(out, reply, sentenceLines && b.paragraph);
        } else if (sentenceLines && b.paragraph) {
            AppendReadText(out, p->plain[b.index], true);
        } else {
            out.Append(p->text[b.index]);
        }
        if (b.paragraph && !b.box.IsEmpty()) {
            out.Append(fmt(" [↗](source-%d-%d)", pageNo, b.index));
        }
        if (translated && language == Language::Bilingual) {
            out.Append(StrL("\n\n> "));
            AppendReadText(out, reply, sentenceLines && b.paragraph, true);
        }
    }
    return ToStrTemp(out);
}

Str MarkdownModel::GetDataForUrl(Str url) {
    ScopedMutex scope(&docAccess);
    TempStr plainUrl = NormalizeMarkdownUrlTemp(url);
    Str cached = GetCachedData(plainUrl);
    if (cached) {
        return cached;
    }

    if (archive) {
        Str data = ArchiveResource(plainUrl);
        return data ? CacheData(plainUrl, data) : Str{};
    }
    if (readSource) {
        int page = pages.Find(plainUrl) + 1;
        if (!page) {
            Str png = ReadFigure(plainUrl);
            return png ? CacheData(plainUrl, png) : Str{};
        }
        Str md = ReadPageTemp(page);
        if (!len(md)) {
            return {};
        }
#if defined(SUMATRA_NG)
        return CacheData(plainUrl, str::Dup(md));
#else
        return CacheData(plainUrl, ReadModeHtmlPage(md));
#endif
    }
    Str data = PageScriptData(plainUrl);
    if (len(data) == 0) {
        TempStr filePath = VirtualUrlToFileTemp(plainUrl);
        // in html mode every resource (the page, images, linked pages) is served raw;
        // in markdown mode .md/.markdown/.html are rendered to a styled page and other
        // resources (images) are served raw
        bool renderMd = !isHtml && filePath &&
                        (str::EndsWithI(filePath, StrL(".md")) || str::EndsWithI(filePath, StrL(".markdown")) ||
                         str::EndsWithI(filePath, StrL(".html")));
        if (renderMd) {
            Str md = file::ReadFile(filePath);
            if (md) {
                data = MarkdownToHtmlPage(md);
            }
            str::Free(md);
        } else if (filePath) {
            data = file::ReadFile(filePath);
        }
    }

    if (len(data) == 0) {
        str::Free(data);
        return {};
    }
    return CacheData(plainUrl, data);
}

#if defined(SUMATRA_NG)
// ng: Markdown is drawn with elements; only HTML needs the web view
BrowserView* MarkdownModel::CreateView(MainWindow* win, HWND hwndParent) {
    if (isHtml) {
        return BrowserDocController::CreateView(win, hwndParent);
    }
    return BrowserViewCreateMarkdown(win, this, BrowserVirtualHost());
}

EngineBase* MarkdownModel::OpenAsPages() const {
    if (readSource || archive) {
        return nullptr;
    }
    return isHtml ? nullptr : CreateEngineFromFile(fileName, nullptr, true);
}

Str MarkdownModel::GetMarkdownForUrl(Str url) {
    if (readSource || archive) {
        return str::Dup(GetDataForUrl(url));
    }
    TempStr filePath = VirtualUrlToFileTemp(NormalizeMarkdownUrlTemp(url));
    if (len(filePath) == 0 || !file::Exists(filePath)) {
        return {};
    }
    FileType kind = GuessFileTypeFromName(filePath);
    if (kind != FileType::Markdown) {
        // a link to a picture or a text file: what a web view shows for it
        Str name = path::GetBaseNameTemp(filePath);
        if (IsEngineImageSupportedFileType(kind) || kind == FileType::Svg) {
            return str::Dup(fmt("![%s](<%s>)\n", name, url::EncodePathTemp(name)));
        }
        Str text = file::ReadFile(filePath);
        Str md = str::Dup(fmt("~~~~~~~~~~\n%s\n~~~~~~~~~~\n", text));
        str::Free(text);
        return md;
    }
    Str src = file::ReadFile(filePath);
    Str md = MarkdownForTextView(src, GetWebDocStyle(FileType::Markdown).preserveLineBreaks);
    str::Free(src);
    // an empty file is a page, too
    return str::IsNull(md) ? str::Dup(StrL("\n")) : md;
}
#endif

// engine-owned; do not delete
IPageDestination* MarkdownModel::GetNamedDest(Str name) {
    TempStr url = UrlPathTemp(name);
    int pageNo = 0;
    TempStr filePath = VirtualUrlToFileTemp(url);
    if (filePath) {
        pageNo = pages.Find(filePath) + 1;
    }
    pageNo = std::max(pageNo, 1);
    return NewMarkdownNamedDest(poolAlloc, url, pageNo);
}

TocTree* MarkdownModel::GetToc() {
    return tocTree;
}

bool MarkdownModel::IsSupportedFileType(FileType kind) {
    return kind == FileType::Markdown || kind == FileType::HTML;
}

bool MarkdownModel::IsHtmlFileType(FileType kind) {
    return kind == FileType::HTML;
}

bool MarkdownModel_UnitTestBrowserNavigationUrl() {
    Str url = StrL("https://sumatrapdf.markdown/issue-5842.html#target-heading");
    if (!str::Eq(MarkdownBrowserNavigationUrl(url), StrL("issue-5842.html#target-heading"))) {
        return false;
    }
    Str spacedFrag = StrL("https://sumatrapdf.markdown/dir/Test%20Test.html#heading");
    if (!str::Eq(MarkdownBrowserNavigationUrl(spacedFrag), StrL("dir/Test%20Test.html#heading"))) {
        return false;
    }
    // the name's own '#' is already %23, so only the real fragment is one
    Str hashName = StrL("https://sumatrapdf.markdown/C%231.html#heading");
    return str::Eq(UrlPathTemp(hashName), StrL("https://sumatrapdf.markdown/C%231.html"));
}

// trace items own their strings: the full TOC is built on a background thread,
// which must not touch the model's arena (the model can go away under it)
static void FreeTocTrace(Vec<BrowserTocTraceItem>& tocTrace) {
    for (BrowserTocTraceItem& ti : tocTrace) {
        str::Free(ti.title);
        str::Free(ti.url);
    }
    VecReset(tocTrace);
}

static void AppendFileTocTraceItem(Vec<BrowserTocTraceItem>& tocTrace, Str filePath, Str pageUrl, int pageNo) {
    BrowserTocTraceItem fileItem;
    // first-level items show the full file name, extension included
    fileItem.title = str::Dup(path::GetBaseNameTemp(filePath));
    fileItem.url = str::Dup(pageUrl);
    fileItem.level = 1;
    fileItem.pageNo = pageNo;
    VecAppend(tocTrace, fileItem);
}

// The TOC we can build without reading a single file. Parsing every sibling
// .html file to find its headings takes minutes in a directory with thousands
// of them (#5918), so the document opens with this and BuildFullToc() replaces
// it when it's ready.
static TocTree* BuildFilesOnlyToc(Arena* arena, StrVec& pages, Str baseDir, bool isHtml) {
    Vec<BrowserTocTraceItem> tocTrace;
    for (int i = 0; i < len(pages); i++) {
        Str filePath = pages[i];
        AppendFileTocTraceItem(tocTrace, filePath, FileToVirtualUrlTemp(filePath, baseDir, isHtml), i + 1);
    }
    TocTree* res = BuildBrowserTocTree(arena, tocTrace);
    FreeTocTrace(tocTrace);
    return res;
}

// the real TOC: every file plus the hierarchy of headings inside it
static TocTree* BuildFullToc(Arena* arena, StrVec& pages, Str baseDir, bool isHtml) {
    Vec<MarkdownFileToc> fileTocs;
    ParseMarkdownTocsParallel(pages, isHtml, fileTocs);

    Vec<BrowserTocTraceItem> tocTrace;
    for (int i = 0; i < len(fileTocs); i++) {
        MarkdownFileToc& ft = fileTocs[i];
        int pageNo = i + 1;
        TempStr pageUrl = FileToVirtualUrlTemp(ft.filePath, baseDir, isHtml);
        AppendFileTocTraceItem(tocTrace, ft.filePath, pageUrl, pageNo);

        for (MarkdownHeadingItem& hi : *ft.headings) {
            TempStr destUrl = pageUrl;
            if (hi.anchor) {
                destUrl = str::JoinTemp(pageUrl, fmt("#%s", hi.anchor));
            }
            BrowserTocTraceItem hItem;
            hItem.title = str::Dup(hi.title);
            hItem.url = str::Dup(destUrl);
            hItem.level = hi.level + 1;
            hItem.pageNo = pageNo;
            VecAppend(tocTrace, hItem);
        }
    }

    for (MarkdownFileToc& ft : fileTocs) {
        str::Free(ft.filePath);
        for (MarkdownHeadingItem& hi : *ft.headings) {
            str::Free(hi.title);
            str::Free(hi.anchor);
        }
        delete ft.headings;
    }

    TocTree* res = BuildBrowserTocTree(arena, tocTrace);
    FreeTocTrace(tocTrace);
    return res;
}

// Runs on the UI thread when the background build finished. The model clears
// task->model when it goes away, so a document closed mid-build just drops the
// result on the floor.
static void MarkdownTocBuildFinished(MarkdownTocBuildTask* task) {
    AutoDelete<MarkdownTocBuildTask> delTask(task);
    ScopedMutex scope(&task->lock);
    MarkdownModel* mm = task->model;
    // the task is deleted on every path, so the model must drop its pointer
    // even when the result is discarded, or ~MarkdownModel touches freed memory
    if (mm) {
        mm->tocBuildTask = nullptr;
    }
    if (!mm) {
        return;
    }
    mm->SetToc(task->tocTree);
    task->tocTree = nullptr;
}

static void MarkdownTocBuildThread(MarkdownTocBuildTask* task) {
    Arena* tocArena = ArenaNew();
    task->tocTree = BuildFullToc(tocArena, task->pages, task->baseDir, task->isHtml);
    if (!task->tocTree) {
        ArenaDelete(tocArena);
    }
    auto fn = MkFunc0(MarkdownTocBuildFinished, task);
    uitask::Post(fn, "MarkdownTocBuildFinished");
}

// take ownership of a newly built TOC and let the UI show it. The old tree is
// deleted only after the UI dropped its references to it (TocChanged rebuilds
// the tree view, which holds TocItem pointers).
void MarkdownModel::SetToc(TocTree* newToc) {
    if (!newToc) {
        return;
    }
    TocTree* old = tocTree;
    tocTree = newToc;
    if (cb) {
        cb->TocChanged(this);
    }
    DestroyOwnedTocTree(old);
}

// Archive URLs are relative to the ZIP root. They never enter the
// filesystem or sibling-document lookup used for ordinary Markdown.
static bool IsArchivePage(Str name) {
    return str::EndsWithI(name, StrL(".md")) || str::EndsWithI(name, StrL(".markdown"));
}

// Keep the real .md names so relative links work, but tell the web view
// these responses are rendered HTML, not plain text.
bool MarkdownModel::ServesHtml(Str url) const {
    return archive && IsArchivePage(UrlPathTemp(url));
}

bool MarkdownModel::LoadArchive() {
    archive = OpenArchiveFromFile(fileName, false);
    if (!archive || archive->format != Archive::Format::Zip || archive->isEncrypted) {
        return false;
    }
    int start = 1;
    for (auto* fi : archive->GetFileInfos()) {
        Str name = fi->name;
        if (fi->isDir || !IsArchivePage(name) || !IsRelPathInDir(name) || str::StartsWith(name, StrL("__MACOSX/"))) {
            continue;
        }
        pages.Append(fmt("%s%s", Str(kMdVirtualHost), url::EncodePathTemp(name)));
        if (str::EqI(name, StrL("index.md")) || str::EqI(name, StrL("README.md")) ||
            str::EqI(name, StrL("document.md"))) {
            start = len(pages);
        }
    }
    if (len(pages) == 0) {
        return false;
    }
    if (len(pages) > 1) {
        Vec<BrowserTocTraceItem> trace;
        for (int i = 0; i < len(pages); i++) {
            AppendFileTocTraceItem(trace, url::DecodeTemp(pages[i]), pages[i], i + 1);
        }
        Arena* arena = ArenaNew();
        tocTree = BuildBrowserTocTree(arena, trace);
        if (!tocTree) ArenaDelete(arena);
        FreeTocTrace(trace);
    }
    currentPageNo = start;
#if defined(SUMATRA_NG)
    allowsPrinting = false;
#endif
    return true;
}

Str MarkdownModel::ArchiveResource(Str url) {
    if (!str::TrimPrefix(url, Str(kMdVirtualHost))) {
        return {};
    }
    Str name = url::DecodeTemp(url);
    if (!IsRelPathInDir(name)) {
        return {};
    }
    bool markdown = IsArchivePage(name);
    if (!markdown && !IsEngineImageSupportedFileType(GuessFileTypeFromName(name, true))) {
        return {};
    }
    int id = archive->GetFileId(name);
    if (id < 0 || archive->GetFileInfos()[id]->fileSizeUncompressed > 64 * 1024 * 1024) {
        return {};
    }
    auto* fi = archive->GetFileDataById(id);
    if (!fi || !fi->data) {
        return {};
    }
    Str src(fi->data, fi->fileSizeUncompressed);
    if (!markdown) {
        return GfxFileExtFromDataTemp(src) ? str::Dup(src) : Str{};
    }
#if defined(SUMATRA_NG)
    return MarkdownForTextView(src, GetWebDocStyle(FileType::Markdown).preserveLineBreaks);
#else
    return ReadModeHtmlPage(src);
#endif
}

bool MarkdownModel::Load(Str fileName) {
    // a path that doesn't exist would otherwise open as the sibling .md files of
    // whatever directory it names, with the missing file itself as a 404 page
    if (!file::Exists(fileName)) {
        return false;
    }
    str::ReplaceWithCopy(&this->fileName, fileName);
    if (IsMarkdownArchive(fileName)) {
        return LoadArchive();
    }
    str::ReplaceWithCopy(&baseDir, path::GetDirTemp(fileName));
    isHtml = IsHtmlFileType(GuessFileType(fileName, true));

    // .md files in a folder are usually one set of docs, .html files usually aren't (#6448)
    StrVec mdFiles;
    if (isHtml) {
        mdFiles.Append(fileName);
    } else {
        CollectMarkdownFiles(baseDir, fileName, false, mdFiles);
    }
    if (len(mdFiles) == 0) {
        return false;
    }

    pages = mdFiles;
    // show the files right away, then fill in the headings in the background
    Arena* tocArena = ArenaNew();
    tocTree = BuildFilesOnlyToc(tocArena, pages, baseDir, isHtml);
    if (!tocTree) {
        ArenaDelete(tocArena);
    }

    auto* task = new MarkdownTocBuildTask;
    task->model = this;
    task->pages = pages;
    task->baseDir = str::Dup(baseDir);
    task->isHtml = isHtml;
    tocBuildTask = task;
    auto fn = MkFunc0(MarkdownTocBuildThread, task);
    ThreadHandle th = StartThread(fn, StrL("MarkdownTocBuild"));
    SafeCloseThreadHandle(&th);

    // Prefer path::IsSame: DirIter paths may differ from the open path in
    // case, separators, or long/short form, so StrVec::Find can miss.
    int openedIdx = -1;
    for (int i = 0; i < len(pages); i++) {
        if (path::IsSame(pages[i], fileName)) {
            openedIdx = i;
            break;
        }
    }
    currentPageNo = openedIdx >= 0 ? openedIdx + 1 : 1;
    currentPageUrl = {};
    return true;
}

// Each page is a private URL. No directory scan, file-backed navigation,
// external resources or generated Markdown files for this model.
MarkdownModel* MarkdownModel::CreateReadMode(EngineBase* source, u64 tabId, int pageNo, DocControllerCallback* cb) {
    auto* md = new MarkdownModel(cb);
    source->AddRef();
    md->readSource = source;
    md->readSourceTabId = tabId;
    md->RefreshReadMode(pageNo);
    return md;
}

void MarkdownModel::ReloadReadPage() {
    SaveHtmlScrollPos();
    {
        ScopedMutex scope(&docAccess);
        ClearDataCache();
    }
    GoToPage(currentPageNo, false);
}

// OCR and page edits in the original tab can change even a previously visited page.
void MarkdownModel::RefreshReadMode(int pageNo) {
#if defined(SUMATRA_NG)
    // The native Markdown viewer prints via a file, which the reader doesn't have.
    allowsPrinting = false;
#else
    allowsPrinting = gDisableDocumentRestrictions || readSource->AllowsPrinting();
#endif
    {
        ScopedMutex scope(&docAccess);
        ClearDataCache();
        language = Language::Original;
        translationRequest = 0;
        translationPaused = false;
        DeleteVecMembers(readPages);
        running.Reset();
        int count = readSource->PageCount();
        if (count != PageCount()) {
            pages.Reset();
            for (int i = 1; i <= count; i++) {
                pages.Append(fmt("%sread-%d.html", Str(kMdVirtualHost), i));
            }
        }
    }
    GoToPage(pageNo, true);
}

MarkdownModel* MarkdownModel::Create(Str fileName, DocControllerCallback* cb) {
    auto* mm = new MarkdownModel(cb);
    if (!mm->Load(fileName)) {
        delete mm;
        return nullptr;
    }
    return mm;
}
