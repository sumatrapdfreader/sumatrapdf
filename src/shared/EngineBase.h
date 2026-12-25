/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct fz_outline;
struct fz_link;
struct Pixmap;
struct RenderedBitmap;
struct IPageDestination;
struct TocItem;
struct PropValue;
struct PageTextCache;
enum class DocProp : u8;
class EngineBase;

#include "ChapterTable.h"

struct ILinkHandler {
    virtual ~ILinkHandler() = default;
    virtual void GotoLink(IPageDestination*) = 0;
    virtual void GotoNamedDest(Str) = 0;
    virtual void GoToPage(int pageNo, bool addNavPoint) = 0;
    virtual bool GoToNextPage() = 0;
    virtual bool GoToPrevPage(bool toBottom = false) = 0;
    virtual void ScrollTo(IPageDestination*) = 0;
    virtual void ScrollTo(int pageNo, RectF rect, float zoom) = 0;
    // flash a box the document asks to point out after a jump (EPLAN links)
    virtual void MarkDestination(int pageNo, RectF rect) = 0;
    virtual void LaunchURL(Str) = 0;
    virtual void LaunchFile(Str path, IPageDestination*) = 0;
    // first ToC entry whose title (partially) matches name; nullptr if none
    virtual TocItem* FindTocItem(TocItem* item, Str name, bool partially) = 0;
};

enum class PageInfoState {
    Unknown,
    Known,
    Error,
};

extern Kind kindEngineMupdf;
extern Kind kindEngineDjVu;
extern Kind kindEngineImage;
extern Kind kindEngineImageDir;
extern Kind kindEngineComicBooks;
extern Kind kindEnginePostScript;
extern Kind kindEngineDvi;
extern Kind kindEngineCaj;
extern Kind kindEngineEpub;
extern Kind kindEngineFb2;
extern Kind kindEngineMobi;
extern Kind kindEnginePdb;
extern Kind kindEngineChm;
extern Kind kindEngineHtml;

bool IsExternalUrl(Str url);

/* certain OCGs will only be rendered for some of these (e.g. watermarks) */
enum class RenderTarget {
    View,
    Print,
    Export
};

struct PageLayout {
    enum class Type {
        Single = 0,
        Facing,
        Book,
    };
    PageLayout() = default;
    explicit PageLayout(Type t) { type = t; }
    Type type{Type::Single};
    bool r2l = false;
    // the document stated its reading direction (PDF /Direction or EPUB
    // page-progression-direction), so r2l is its wish rather than our default.
    // A remembered setting must not silently overrule it
    bool r2lDeclared = false;
    bool nonContinuous = false;
};

// PDF page boxes (ISO 32000). MediaBox is required; Crop/Bleed/Trim/Art are
// optional and inherit from the parent /Pages node. They are per-page.
enum class PdfPageBoxKind : u8 {
    Media = 0,
    Crop,
    Bleed,
    Trim,
    Art
};

struct PdfPageBox {
    PdfPageBoxKind kind{};
    RectF rect;
};

const char* PdfPageBoxName(PdfPageBoxKind kind);

extern Kind kindDestinationNone;
extern Kind kindDestinationScrollTo;
extern Kind kindDestinationLaunchURL;
extern Kind kindDestinationLaunchEmbedded;
extern Kind kindDestinationAttachment;
extern Kind kindDestinationLaunchFile;
extern Kind kindDestinationDjVu;
extern Kind kindDestinationMupdf;
extern Kind kindDestinationJsMenu;

// text is a UTF-8 byte string, coords has one entry per Unicode codepoint
struct PageText {
    Str text;
    Rect* coords = nullptr;
    QuadF* quads = nullptr; // glyph corners; null when the engine only has AABBs
    int nCodepoints = 0;    // number of Unicode codepoints and bounding boxes in coords
};

enum class OcrPageMode {
    Add,
    Redo,
};

void FreePageText(PageText*);

// a link destination
struct IPageDestination : KindBase {
    // page the destination points to (-1 for external destinations such as URLs)
    int pageNo = -1;
    RectF rect;
    float zoom = 0.f;
    // chapter-aware equivalent of pageNo; invalid until resolved
    Location loc;
    // an EPUB footnote reference: a click shows the note in a popup
    bool isNoteRef = false;
    bool isBrokenPdfFootnote = false;

    virtual ~IPageDestination() = default;

    // rectangle of the destination on the above returned page
    virtual RectF GetRect() { return rect; }
    // optional zoom level on the above returned page
    virtual float GetZoom() { return zoom; }
    // anchor point (x, y) on the destination page; rect's dx/dy may be 0.
    // Default falls back to GetRect (callers should still tolerate (0,0)).
    virtual RectF GetDestPoint() { return GetRect(); }

    // string value associated with the destination (e.g. a path or a URL)
    virtual Str GetValue() { return {}; }
    // the name of this destination (reverses EngineBase::GetNamedDest) or nullptr
    // (mainly applicable for links of type "LaunchFile" to PDF documents)
    virtual Str GetName() { return {}; }
};

static inline bool IsLaunchLinkKind(Kind kind) {
    return kind == kindDestinationLaunchURL || kind == kindDestinationLaunchFile;
}

// true when the destination's value is an address worth copying (a URL or a
// file path). A link inside the document has no address; its value is the
// description the PDF gives it, which is for showing, not for copying
static inline bool PageDestHasAddress(IPageDestination* dest) {
    if (!dest || len(dest->GetValue()) == 0) {
        return false;
    }
    return IsLaunchLinkKind(dest->GetKind());
}

static inline int PageDestGetPageNo(IPageDestination* dest) {
    return dest ? dest->pageNo : -1;
}

// anchor point on the destination page (x, y in user-space). Returns {0,0,0,0}
// when the destination has no specific anchor.
static inline RectF PageDestGetDestPoint(IPageDestination* dest) {
    return dest ? dest->GetDestPoint() : RectF{};
}

struct PageDestinationURL : IPageDestination {
    Str url;
    Str displayUrl;

    PageDestinationURL(Str u) {
        ReportIf(len(u) == 0);
        kind = kindDestinationLaunchURL;
        url = str::Dup(u);
    }

    ~PageDestinationURL() override {
        str::Free(url);
        str::Free(displayUrl);
    }

    Str GetValue() override {
        if (len(url) == 0) {
            return {};
        }
        if (len(displayUrl) == 0) {
            displayUrl = str::Dup(url::DecodeTemp(url));
        }
        return displayUrl;
    }
};

struct PageDestinationFile : IPageDestination {
    Str path;
    Str dest;
    // PDF GoToR /NewWindow (when known). MuPDF's file: URI conversion does not
    // currently preserve this flag; callers may still set it, and Ctrl+click
    // also opens remote files in a new window.
    bool openInNewWindow = false;

    PageDestinationFile(Str u, Str dest) {
        ReportIf(len(u) == 0);
        kind = kindDestinationLaunchFile;
        path = str::Dup(u);
        this->dest = str::Dup(dest);
    }

    ~PageDestinationFile() override {
        str::Free(path);
        str::Free(dest);
    }

    Str GetValue() override { return path; }

    Str GetName() override { return dest; }
};

struct PageDestination : IPageDestination {
    Str value;
    Str name;
    int embedObjNum = 0;   // PDF object number for embedded file attachment annotations
    int attachmentNo = -1; // index of a kindDestinationAttachment, see PdfLoadAttachments

    ~PageDestination() override;

    Str GetValue() override;
    Str GetName() override;
};

bool ParseJsPopUpMenuItems(Str js, StrVec& items, Vec<int>& levels);
Str ExtractJsCallName(Str js);

// JavaScript app.popUpMenu items (Altium schematic PDFs, issue #1198).
struct PageDestinationJsMenu : IPageDestination {
    StrVec items;
    // what picking each item returns (KiCad, issue #6503); empty when unknown
    StrVec returns;
    // submenu depth of each item, 0 = top; an item followed by a deeper one is
    // that submenu's title (Xpedition, issue #6517). Empty when flat
    Vec<int> levels;
    Str tooltip;

    PageDestinationJsMenu();
    ~PageDestinationJsMenu() override;

    Str GetValue() override;
    int Level(int i);
    bool IsSubmenu(int i);
};

bool ParseJsMenuCallItems(Str js, StrVec& items, StrVec& returns);
bool JsDefinesMenuFunction(Str js, Str name);
bool ParseXpeditionStrings(Str docJs, StrVec& strings);
bool ParseXpeditionMenu(Str linkJs, StrVec& strings, PageDestinationJsMenu* menu);

struct JsMenuAction {
    Str url;
    int pageNo = 0;
    Str copyText;
};
JsMenuAction GetJsMenuAction(PageDestinationJsMenu*, int i);

IPageDestination* NewSimpleDest(int pageNo, RectF rect, float zoom = 0.f, Str value = {});
IPageDestination* NewSimpleDest(Arena* arena, int pageNo, RectF rect, float zoom = 0.f, Str value = {});

// use in PageDestination::GetDestRect for values that don't matter
constexpr float kDestUseDefault = -999.9f;

extern Kind kindPageElementDest;
extern Kind kindPageElementImage;
extern Kind kindPageElementComment;

// an element on a page. Might be clicked, provides tooltip info for hoover
struct IPageElement : KindBase {
    // position of the element on the page
    RectF rect;
    int pageNo = -1;
    // chapter-aware equivalent of pageNo; invalid until resolved
    Location loc;

    virtual ~IPageElement() = default;

    bool Is(Kind expectedKind);
    // page this element lives on (-1 for elements in a ToC)
    int GetPageNo() { return pageNo; }

    // position of the element on page, in page coordinates
    RectF GetRect() { return rect; }

    // string value associated with this element (e.g. displayed in an infotip)
    virtual Str GetValue() { return {}; }
    // if this element is a link, this returns information about the link's destination
    // (the result is owned by the PageElement and MUST NOT be deleted)
    virtual IPageDestination* AsLink() { return nullptr; }
    bool IsLink() { return AsLink() != nullptr; }
};

struct PageElementImage : IPageElement {
    int imageID = -1;

    PageElementImage() { kind = kindPageElementImage; }
};

struct PageElementComment : IPageElement {
    Str comment;

    PageElementComment(Str c) {
        kind = kindPageElementComment;
        comment = str::Dup(c);
    }

    ~PageElementComment() override { str::Free(comment); }

    Str GetValue() override { return comment; }
};

struct PageElementDestination : IPageElement {
    IPageDestination* dest;
    bool destOwned = true; // false if dest is engine-owned (GetNamedDest)
    // a PDF link's /QuadPoints, in page coordinates: when there are any, only
    // these areas within rect are the link (a link broken over two lines)
    Vec<QuadF> quads;

    PageElementDestination(IPageDestination* d, bool owned = true) {
        kind = kindPageElementDest;
        dest = d;
        destOwned = owned;
    }

    ~PageElementDestination() override {
        if (destOwned) {
            delete dest;
        }
    }

    Str GetValue() override { return dest ? dest->GetValue() : Str{}; }
    IPageDestination* AsLink() override { return dest; }
};

// those are the same as F font bitmask in PDF docs
// for TocItem::fontFlags
// https://www.adobe.com/content/dam/acom/en/devnet/pdf/pdfs/PDF32000_2008.pdf page 369
constexpr int kFontBitItalic = 0;
constexpr int kFontBitBold = 1;

// an item in a document's Table of Content
struct TocItem {
    uintptr_t userData = 0;

    TocItem* parent;

    // the item's visible label
    Str title;

    // in some formats, the document can specify the tree item
    // is expanded by default. We keep track if user toggled
    // expansion state of the tree item
    bool isOpenDefault;
    bool isOpenToggled;

    // page this item points to (-1 for non-page destinations)
    // if GetLink() returns a destination to a page, the two should match
    int pageNo;
    // chapter-aware equivalent of pageNo; invalid until resolved
    Location loc;

    // arbitrary number allowing to distinguish this TocItem
    // from any other of the same ToC tree (must be constant
    // between runs so that it can be persisted in FileState::tocState)
    int id;

    int fontFlags; // kFontBitBold, kFontBitItalic
    Color color;

    IPageDestination* dest;
    bool destNotOwned;

    // first child item
    TocItem* child;
    // next sibling
    TocItem* next;

    // caching to speed up ChildAt
    TocItem* currChild;
    int currChildNo;

    void AddSiblingAtEnd(TocItem* sibling);

    int ChildCount();
    TocItem* ChildAt(int n);
    bool IsExpanded();

    bool PageNumbersMatch() const;
};

TocItem* AllocTocItem(Arena* arena, Str title, int pageNo);
void FreeTocItemRec(Arena* arena, TocItem* item);
int TocItemsFreedGeneration();

struct TocTree : TreeModel {
    TocItem* root = nullptr;
    Arena* arena = nullptr;

    TocTree() = default;
    explicit TocTree(TocItem* root, Arena* arena = nullptr);
    ~TocTree() override;

    TreeItem Root() override;

    Str Text(TreeItem) override;
    TreeItem Parent(TreeItem) override;
    int ChildCount(TreeItem) override;
    TreeItem ChildAt(TreeItem, int idx) override;
    bool IsExpanded(TreeItem) override;

    void SetUserData(TreeItem, uintptr_t) override;
    uintptr_t GetUserData(TreeItem) override;
};

TocTree* AllocTocTree(Arena* arena, TocItem* root);
void DestroyTocTree(TocTree* tree);

void EnsureFullLayout(EngineBase* engine);

// a helper that allows for rendering interruptions in an engine-agnostic way
class AbortCookie {
  public:
    virtual ~AbortCookie() = default;
    // aborts a rendering request (as far as possible)
    // note: must be thread-safe
    virtual void Abort() = 0;
    virtual void* GetData() = 0;
};

struct DarkModeProfile;

struct RenderPageArgs {
    int pageNo = 0;
    // chapter-aware equivalent of pageNo; invalid until resolved
    Location loc;
    float zoom = 0.f;
    int rotation = 0;
    /* if nullptr: defaults to the page's mediabox */
    RectF* pageRect = nullptr;
    RenderTarget target = RenderTarget::View;
    // the caller paints a background first and composites the page over it, so
    // a page with transparency should keep its alpha instead of being flattened
    // onto white. Only the canvas does that; print and export need an opaque
    // page, and so does anything that blits the result with SRCCOPY (#5844)
    bool keepAlpha = false;
    // clear the page pixmap to alpha 0 so the canvas background (solid colour
    // or a checkerboard) shows through unpainted areas (issue #1809)
    bool transparentBackdrop = false;
    AbortCookie** cookie_out = nullptr;
    // dark/recolor rendering profile for View renders (see PdfDarkMode.h);
    // owned by the caller, only valid for the duration of RenderPage()
    const DarkModeProfile* darkProfile = nullptr;

    RenderPageArgs(int pageNo, float zoom, int rotation, RectF* pageRect = nullptr,
                   RenderTarget target = RenderTarget::View, AbortCookie** cookie_out = nullptr);
};

// reported from the background chapter-layout thread after each chapter
struct ChapterLayoutProgress {
    int done = 0;
    int total = 0;
    bool finished = false;
};

enum class TransformDir {
    ToScreen,
    ToPage
};
PointF TransformPagePoint(PointF pt, SizeF page, float zoom, int rotation, TransformDir dir);

class EngineBase {
  public:
    Kind kind = nullptr;

    Arena* arena = nullptr;
    int instanceId = 0;          // distinguish reopened documents even when the allocator reuses an address
    AtomicRefCount refCount = 1; // starts life as acquired
    // the default file extension for a document like
    // the currently loaded one (e.g. L".pdf")
    Str defaultExt;
    PageLayout preferredLayout;
    float fileDPI = 96.0f;
    bool isImageCollection = false;
    // a document laid out into pages we choose (epub, mobi, fb2, html...),
    // as opposed to one with fixed pages. the ebook settings only apply to
    // these, so the UI uses it to decide what to offer (#4600)
    bool isReflowable = false;
    bool allowsPrinting = true;
    bool allowsCopyingText = true;
    bool isPasswordProtected = false;
    // hex-encoded password fingerprint + crypt key; arena-allocated
    Str decryptionKey;
    bool hasPageLabels = false;
    // bumped when IPageElement objects handed out by GetElements() are freed
    // (e.g. after a content edit); holders compare it before using a pointer
    AtomicInt elementsGeneration = 0;
    int logicalPageCount = 0;
    bool hideAnnotations = false;
    bool disableAntiAlias = false;
    bool disableAutoLinks = false;
    int pageCount = -1;

    // TODO: migrate other engines to use this
    Str fileNameBase;

    EngineBase();

    // creates a clone of this engine (e.g. for printing on a different thread)
    virtual EngineBase* Clone() = 0;

    int AddRef();
    bool Release();

    void AppendError(Str msg);
    bool HasErrors();
    TempStr GetErrorsTextTemp();

    int PageCount();

    // chapter-aware page addressing; single-chapter engines report ChapterCount() == 1
    // and behave exactly as the flat pageNo API always has
    int ChapterCount();
    bool HasChapters();
    int ChapterPageCount(int chapter);
    bool IsChapterLaidOut(int chapter);
    Location LocationFromPageNo(int pageNo);
    int PageNoFromLocation(Location loc);
    Location NextLocation(Location loc);
    Location PrevLocation(Location loc);
    Location LastLocation();
    Location ClampLocation(Location loc);
    int LayoutGeneration();
    void EnsureAllChaptersLaidOut();
    int ChaptersLaidOut();
    void StartBackgroundChapterLayout();
    void CancelBackgroundChapterLayout();
    bool LayoutJobCurrent(int id);
    void ReportLayoutProgress(int done, int total, bool finished);
    void FlushPageCount();
    // lay out any chapter the background thread only warmed, then notify once
    void PublishWarmedChapters();
    // called (from any thread) whenever LayoutGeneration() actually changes
    void SetOnLayoutChanged(const Func0& fn) { onLayoutChanged = fn; }
    void SetOnChapterLayoutProgress(const Func1<ChapterLayoutProgress*>& fn) { onChapterLayoutProgress = fn; }

    virtual int LayOutChapter(int chapter);
    virtual void WarmChapter(int chapter);
    virtual TempStr MakeBookmarkTemp(Location loc);
    virtual Location LookupBookmark(Str s);
    virtual Location ResolveDest(IPageDestination* dest);

    // the box containing the visible page content (usually RectF(0, 0, pageWidth, pageHeight))
    virtual RectF PageMediabox(int pageNo) = 0;
    virtual RectF PageContentBox(int pageNo, RenderTarget target = RenderTarget::View);
    // the content box of only what the page draws inside region (page space)
    virtual RectF PageContentBoxWithin(int pageNo, RectF region);
    virtual void GetPdfPageBoxes(int pageNo, Vec<PdfPageBox>& out);

    // renders a page into a cacheable Pixmap
    // (*cookie_out must be deleted after the call returns)
    virtual Pixmap* RenderPage(RenderPageArgs& args) = 0;

    PointF Transform(PointF pt, int pageNo, float zoom, int rotation, bool inverse = false);
    virtual RectF Transform(const RectF& rect, int pageNo, float zoom, int rotation, bool inverse = false);

    // returns the binary data for the current file
    // (e.g. for saving again when the file has already been deleted)
    // caller needs to free() the result
    virtual Str GetFileData() = 0;

    // saves a copy of the current file under a different name (overwriting an existing file)
    virtual bool SaveFileAs(Str dstPath) = 0;

    // extracts all text found in the given page (and optionally also the
    // coordinates of the individual glyphs)
    // caller needs to free() the result and *coordsOut (if coordsOut is non-nullptr)
    virtual PageText ExtractPageText(int) { return {}; }
    virtual bool TryExtractPageText(int pageNo, PageText* out);

    bool HasTextForPage(int pageNo);
    bool CanSelectPageText();
    void RequestTextExtraction(int pageNo);
    Str GetTextForPage(int pageNo, int* lenOut = nullptr, Rect** coordsOut = nullptr, QuadF** quadsOut = nullptr);
    bool TryGetTextForPage(int pageNo, int* lenOut = nullptr, Rect** coordsOut = nullptr, QuadF** quadsOut = nullptr);
    u64 TextCacheRevision();
    bool HasOcrText(int pageNo);
    PageText OcrSourceText(int pageNo);
    bool CacheOcrPageText(int pageNo, u64 revision, const PageText& source, PageText* text, OcrPageMode mode);
    void InvalidateTextForPage(int pageNo);
    virtual void ReleaseTextExtractionThreadContext() {}
    // pages where clipping doesn't help are rendered in larger tiles
    virtual bool HasClipOptimizations(int /*pageNo*/) { return false; }

    // access to various document properties (such as Author, Title, etc.)
    virtual TempStr GetPropertyTemp(DocProp prop) = 0;

    virtual void GetProperties(Vec<PropValue>& propsOut);

    virtual bool AllowsPrinting() const;

    // returns a list of all available elements for this page
    // caller must delete the Vec but not the elements inside the vector
    virtual Vec<IPageElement*> GetElements(int pageNo) = 0;
    virtual bool TryGetElements(int pageNo, Vec<IPageElement*>* out);

    // returns the element at a given point or nullptr if there's none
    virtual IPageElement* GetElementAtPos(int pageNo, PointF pt) = 0;

    virtual IPageDestination* GetNamedDest(Str name);

    // 1-based page from safe PDF /OpenAction GoTo, or 0 (issue #1631)
    virtual int GetOpenActionPageNo() { return 0; }

    virtual bool HasToc();

    virtual TocTree* GetToc();

    int LogicalPageCount();

    virtual TempStr GetPageLabelTemp(int pageNo) const;

    virtual int GetPageByLabel(Str label) const;

    // loads the given page so that the time required can be measured
    // without also measuring rendering times
    virtual bool BenchLoadPage(int /*pageNo*/) { return true; }

    Str FilePath() const;

    virtual RenderedBitmap* GetImageForPageElement(IPageElement*);
    virtual Str GetImageDataForPageElement(IPageElement*);
    virtual Str GetImagePngForPageElement(IPageElement*);

    virtual bool HandleLink(IPageDestination*, ILinkHandler*);

    // bitmap regions (in device pixels of the rendered tile) whose original
    // colors should be preserved by the dark-mode bitmap recolor pass
    // (photos / artwork); default: none
    virtual void GetBitmapRecolorSkipRects(int, float, int, const RectF&, Size, Vec<Rect>& skipRects) {
        VecClear(skipRects);
    }

    void SetFilePath(Str s);

  protected:
    virtual ~EngineBase();

    void SetPageCountFromChapters();

    ChapterTable chapters;
    Func0 onLayoutChanged;
    Func1<ChapterLayoutProgress*> onChapterLayoutProgress;
    int notifiedGeneration = 0;
    // bumped to drop an in-flight background layout (close, restyle, restart)
    AtomicInt layoutJob = 0;

    // per-chapter cached text (PageTextCache, defined in EngineBase.cpp)
    PageTextCache* pageTextCache = nullptr;
    Mutex textCacheLock;

    str::Builder errors;
    Mutex errorsLock;

  private:
    enum class TextReadMode {
        Blocking,
        Nonblocking
    };
    bool ReadPageText(int pageNo, TextReadMode mode, Str& text, int* lenOut, Rect** coordsOut, QuadF** quadsOut);
    Location TextLocation(int pageNo);
    void EnsureChapterTable();
};

class EnginePdfProxy : public EngineBase {
  public:
    RectF PageMediabox(int pageNo) override;
    RectF PageContentBox(int pageNo, RenderTarget target = RenderTarget::View) override;
    RectF PageContentBoxWithin(int pageNo, RectF region) override;
    Pixmap* RenderPage(RenderPageArgs& args) override;
    RectF Transform(const RectF& rect, int pageNo, float zoom, int rotation, bool inverse = false) override;
    Str GetFileData() override;
    PageText ExtractPageText(int pageNo) override;
    bool HasClipOptimizations(int pageNo) override;
    TempStr GetPropertyTemp(DocProp prop) override;
    bool BenchLoadPage(int pageNo) override;
    Vec<IPageElement*> GetElements(int pageNo) override;
    RenderedBitmap* GetImageForPageElement(IPageElement* ipel) override;
    Str GetImageDataForPageElement(IPageElement* ipel) override;
    Str GetImagePngForPageElement(IPageElement* ipel) override;
    bool TryGetElements(int pageNo, Vec<IPageElement*>* out) override;
    bool TryExtractPageText(int pageNo, PageText* out) override;
    void ReleaseTextExtractionThreadContext() override;
    void GetPdfPageBoxes(int pageNo, Vec<PdfPageBox>& out) override;
    int GetOpenActionPageNo() override;
    Location ResolveDest(IPageDestination* dest) override;
    TempStr GetPageLabelTemp(int pageNo) const override;
    int GetPageByLabel(Str label) const override;
    void GetBitmapRecolorSkipRects(int pageNo, float zoom, int rotation, const RectF& renderPageRect, Size bmpSize,
                                   Vec<Rect>& skipRects) override;
    IPageElement* GetElementAtPos(int pageNo, PointF pt) override;
    bool HandleLink(IPageDestination* dest, ILinkHandler* lh) override;
    IPageDestination* GetNamedDest(Str name) override;
    TocTree* GetToc() override;

    EngineBase* pdfEngine = nullptr;
    void CopyStateFromPdfEngine();

  protected:
    ~EnginePdfProxy() override;
};

extern Func1<EngineBase*> gOnEngineDestroyed;

struct PasswordUI {
    virtual Str GetPassword(Str path, u8* fileDigest, u8 decryptionKeyOut[32], bool* saveKey) = 0;
    // whether caj2pdf may be downloaded; a load nobody is watching can't ask
    virtual bool ConfirmCaj2pdfDownload() { return false; }
    virtual ~PasswordUI() = default;
};

enum class PdfDuplexPref {
    Simplex,
    FlipShortEdge,
    FlipLongEdge
};

// print-related entries read from a PDF's /ViewerPreferences dictionary
// (issue #534). Each value has a matching "has" flag because the keys are
// all optional.
struct PdfViewerPrintPrefs {
    bool hasPickTrayByPdfSize = false;
    bool pickTrayByPdfSize = false;
    bool hasNumCopies = false;
    int numCopies = 0;
    bool hasDuplex = false;
    PdfDuplexPref duplex = PdfDuplexPref::Simplex;
    bool hasPrintScaling = false;
    bool printScalingNone = false; // true when /PrintScaling is /None
};

bool GetPdfViewerPrintPrefs(EngineBase* engine, PdfViewerPrintPrefs& prefs);
void SetChapterLayoutHold(bool hold);
bool SaveFileOrData(Str srcFilePath, Str data, Str dstFilePath);

template <typename T>
void SafeEngineRelease(T** enginePtr) {
    T* engine = *enginePtr;
    if (engine) {
        engine->Release();
        *enginePtr = nullptr;
    }
}
