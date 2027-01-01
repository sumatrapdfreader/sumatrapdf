/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

class GumboHtmlParser;
struct HtmlToken;
struct PropValue;
enum class DocProp : u8;

struct ImageData {
    Str base;
    // path by which content refers to this image
    Str fileName;
    // document specific id by whcih to find this image
    int fileId{0};
};

void FreeImages(Vec<ImageData>& images);

TempStr NormalizeURLTemp(Str url, Str base);
TempStr DecodeTextToUtf8Temp(Str s, bool isXML = false);
#if IS_DEBUG
bool EbookDoc_UnitTestNormalizeURL();
bool EbookDoc_UnitTestTocFallback();
bool EbookDoc_UnitTestLoading();
#endif

/* ********** EPUB ********** */

struct EpubDoc {
    Archive* archive = nullptr;
    // zip and images are the only mutable members of EpubDoc after initialization;
    // access to them must be serialized for multi-threaded users
    Mutex zipAccess;

    str::Builder htmlData;
    Vec<ImageData> images;
    // the nav document (EPUB 3) and the NCX (EPUB 2); ParseToc() falls back
    // from the first to the second
    Str tocPath;
    Str ncxPath;
    Str fileName;
    Vec<PropValue> props;
    bool isRtlDoc = false;
    // the spine carried page-progression-direction, whatever its value. A
    // document that says "ltr" has still said something
    bool hasReadingDir = false;

    bool Load();

    explicit EpubDoc(Str fileName);
    ~EpubDoc();

    Str GetImageData(Str fileName, Str pagePath);
    Str GetFileData(Str relPath, Str pagePath);

    bool ParseToc(EbookToc& toc);

    static EpubDoc* CreateFromFile(Str path);
    static EpubDoc* CreateFromData(Str data);
};

Str EpubCoverImageData(Str path);

/* ********** FictionBook (FB2) ********** */

#define kFb2TocEntryMark "ToC!Entry!"

struct Fb2Doc {
    Str fileName;

    str::Builder xmlData;
    Vec<ImageData> images;
    Str coverImage;
    Vec<PropValue> props;
    bool isZipped = false;
    bool hasToc = false;

    bool Load(Str data = {});
    void ExtractImage(GumboHtmlParser* parser, HtmlToken* tok);

    explicit Fb2Doc(Str fileName);
    ~Fb2Doc();

    Str GetImageData(Str fileName) const;
    Str GetCoverImage() const;

    bool ParseToc(EbookToc& toc) const;

    static Fb2Doc* CreateFromFile(Str path);
    static Fb2Doc* CreateFromData(Str data);
};

/* ********** PalmDOC (and TealDoc) ********** */

struct PdbReader;

struct PalmDoc {
    Str fileName;
    str::Builder htmlData;
    StrVec tocEntries;

    bool Load();

    explicit PalmDoc(Str path);
    ~PalmDoc();

    bool ParseToc(EbookToc& toc);

    static PalmDoc* CreateFromFile(Str path);
};

/* ********** Plain HTML ********** */

struct HtmlDoc {
    Str fileName;
    Str htmlData;
    Str pagePath;
    Vec<ImageData> images;
    Vec<PropValue> props;

    bool Load();
    Str LoadURL(Str url);

    explicit HtmlDoc(Str path);
    ~HtmlDoc();

    Str GetImageData(Str fileName);
    Str GetFileData(Str relPath);

    static HtmlDoc* CreateFromFile(Str path);
};

// The reading direction an EPUB declares on its spine, without building a whole
// EpubDoc. EPUBs are rendered by EngineMupdf, which doesn't parse it (#1264).
struct EpubReadingDirection {
    bool declared = false;
    bool rtl = false;
};
Archive* OpenEpubArchive(Str path, bool eagerLoad = false);
EpubReadingDirection EpubGetReadingDirection(Str path);
bool EpubParseHeadingToc(Str path, EbookToc& toc, int maxItems, AtomicInt* cancel = nullptr);
void EpubGetMetadata(Str path, Props& props);
void EpubGetSidecarMetadata(Str epubPath, Props& props);
