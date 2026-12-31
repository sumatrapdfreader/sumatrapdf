/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

enum class FileType : u8;
class EngineBase;
struct MainWindow;
struct MarkdownLaunchTask;
struct Archive;
struct ReadModePage;
void QueueReadTranslation(u64 tabId);
void PostReadModeJump(u64 sourceId, EngineBase*, int pageNo, RectF box);
struct MarkdownTocBuildTask;

struct MarkdownModel : BrowserDocController {
    explicit MarkdownModel(DocControllerCallback* cb);
    ~MarkdownModel() override;

    Str GetFilePath() const override;
    Str GetDefaultFileExt() const override;
    TempStr GetPropertyTemp(DocProp prop) override;

    void GoToPage(int pageNo, bool addNavPoint) override;

    TocTree* GetToc() override;
    IPageDestination* GetNamedDest(Str name) override;

    MarkdownModel* AsMarkdown() override;

    static MarkdownModel* Create(Str fileName, DocControllerCallback* cb = nullptr);
    static MarkdownModel* CreateReadMode(EngineBase*, u64 tabId, int pageNo, DocControllerCallback*);
    EngineBase* readSource = nullptr; // held until the reader closes
    u64 readSourceTabId = 0;
    void RefreshReadMode(int pageNo);
    static bool IsSupportedFileType(FileType);
    // a subset of IsSupportedFileType: .html/.htm rendered raw in the browser view
    static bool IsHtmlFileType(FileType);

    void FindAllPages(Str term, bool matchCase, bool wholeWord, int gen) override;

    bool OnBeforeNavigate(Str url, bool newWindow) override;
    void OnDocumentComplete(Str url) override;
    Str GetDataForUrl(Str url) override;
    bool ServesHtml(Str url) const override;
#if defined(SUMATRA_NG)
    Str GetMarkdownForUrl(Str url) override;
    bool AllowRemoteMarkdownImages() const override { return !archive && !readSource; }
    BrowserView* CreateView(MainWindow* win, HWND hwndParent) override;
    // ng: the shown Markdown file laid out as pages, for printing: elements
    // can't go to a printer. Null for HTML. The caller releases it
    EngineBase* OpenAsPages() const;
#endif

    Str fileName;
    Str baseDir;
    // true when displaying .html/.htm files: they are served to the browser raw
    // instead of being rendered from markdown, and the sibling TOC scans .html
    bool isHtml = false;
    bool didCaptureThumbnail = false;
    TocTree* tocTree = nullptr;
    // set while the full TOC (file headings included) is built in the background
    MarkdownTocBuildTask* tocBuildTask = nullptr;
    // set while opening a document a link points at is queued on the UI thread
    MarkdownLaunchTask* launchTask = nullptr;
    Arena* poolAlloc = nullptr;

    Archive* archive = nullptr;
    bool LoadArchive();
    Str ArchiveResource(Str url);
    bool Load(Str fileName);
    void SetToc(TocTree*);
    void MaybeCaptureThumbnail(Str filePath);
    bool DisplayPage(Str pageUrl) override;

    TempStr NormalizeScrollUrlTemp(Str url) const override;
    TempStr ScrollUrlForPageTemp(int pageNo) const override;
    Str BrowserVirtualHost() const override;

    TempStr FileToVirtualUrlTemp(Str filePath) const;
    TempStr VirtualUrlToFileTemp(Str url) const;
    TempStr LinkedDocPathTemp(Str url) const;
    // A reader starts in the original language. Only a user command
    // enables translation. Background find and preload never initiate it.
    enum class Language {
        Original,
        Translated,
        Bilingual
    };
    Language language = Language::Original;
    bool sentenceLines = false;
    u64 readerTabId = 0;
    u64 translationRequest = 0;
    bool translationPaused = false;
    Str translationKey;
    void ReloadReadPage();
    StrVec running;
    Vec<ReadModePage*> readPages;
    ReadModePage* LoadedReadPage(int pageNo) const;
    Str ReadPageTemp(int pageNo);
    Str ReadFigure(Str url);
    bool OpenLinkedDocument(Str url) override;
};
