/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Archive.h"
#include "base/ByteReaderWriter.h"
#include "base/Exif.h"
#include "base/File.h"
#include "base/GuessFileType.h"
#include "base/Pixmap.h"
#include "base/HtmlTags.h"
#include "GumboHtmlParser.h"
#include "base/Timer.h"
#include "base/DirScan.h"

#if OS_WIN
#include "base/Win.h"
#include "base/GdiPlusUtil.h"
#endif

extern "C" {
#include <mupdf/fitz.h>
}

#include "ImageReader.h"
#include "JxlReader.h"
#include "WebpReader.h"
#include "DocProperties.h"
#include "DocController.h"
#include "gui/UIModels.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "CachedObjects.h"
#include "Translations.h"

Kind kindEngineImage = "engineImage";
Kind kindEngineImageDir = "engineImageDir";
Kind kindEngineComicBooks = "engineComicBooks";

// number of decoded images to cache for quicker rendering.
// Sized for multi-threaded prefetch: enough to hold a few visible pages,
// the worker pool's in-flight pages, and a few prefetch slots without
// thrashing. Each cached entry holds the decoded Pixmap, so the
// memory cost scales with image dimensions -- bump cautiously.
constexpr int kMaxImagePageCache = 32;

///// EngineImages methods apply to all types of engines handling full-page images /////

struct ImagePage {
    int pageNo = 0;
    // Decoded forms; at most one is non-null. img (mupdf, lazy) is preferred
    // for RenderPage when available: each render decodes the JPEG at near-
    // target scale (DCT-domain 1/2, 1/4, 1/8 downsampling), so big images
    // displayed at small zooms cost only a fraction of a full-res decode.
    // pixmap is the fallback for decoded frames and transformed renders.
    Pixmap* pixmap = nullptr;
    fz_image* img = nullptr;
    bool ownPixmap = true;
    bool failedToLoad = false;
    // true while LoadPixmapForPage / LoadFzImageForPage is running on a worker;
    // concurrent GetPage callers wait on loaded instead of serializing on cacheLock
    bool loading = false;

    // refcount: cache holds 1, every successful GetPage adds 1.
    // mutated atomically so DropPage's common case (refs > 0 after decrement)
    // doesn't need to acquire cacheLock. ++ stays under cacheLock in GetPage
    // because we need exclusion against eviction-in-progress.
    AtomicInt refs = 1;

    Mutex loadLock;
    ConditionVariable loaded;

    // Serializes lazy fallback pixmap decode for pages initially loaded as
    // fz_image. Different pages have different locks so they render in parallel.
    Mutex drawLock;

    ImagePage(int pageNo, Pixmap* pixmap) {
        this->pageNo = pageNo;
        this->pixmap = pixmap;
    }
    ~ImagePage() {
        // img is dropped by DropPage before delete (it needs the engine's
        // per-thread fz_context to call into mupdf safely).
        ReportIf(img);
    }
};

enum class PixmapDecode {
    AllowHuge,
    SmallOnly,
};

struct ImagePageInfo {
    Vec<IPageElement*> allElements;
    PageElementImage imageElement;
    bool hasImageElement = false;
    RectF mediabox;
    PageInfoState state = PageInfoState::Unknown;
    // raw image bytes; populated lazily by GetImageData for file-backed
    // engines (EngineImage, EngineImageDir). Unused by EngineCbx (which
    // returns a view into the archive's cache).
    Str rawData;
    ImagePageInfo() = default;
    ~ImagePageInfo() { str::Free(rawData); }
};

class EngineImages : public EngineBase {
  public:
    EngineImages();
    ~EngineImages() override;

    RectF PageMediabox(int pageNo) override;

    Pixmap* RenderPage(RenderPageArgs& args) override;

    RectF Transform(const RectF& rect, int pageNo, float zoom, int rotation, bool inverse = false) override;

    Str GetFileData() override;
    bool SaveFileAs(Str dstPath) override;
    PageText ExtractPageText(int /*pageNo*/) override { return {}; }

    Vec<IPageElement*> GetElements(int pageNo) override;
    IPageElement* GetElementAtPos(int pageNo, PointF pt) override;

    RenderedBitmap* GetImageForPageElement(IPageElement* ipel) override;
    Str GetImageDataForPageElement(IPageElement* ipel) override;

    bool BenchLoadPage(int pageNo) override {
        ImagePage* page = GetPage(pageNo);
        if (page) {
            DropPage(page, false);
        }
        return page != nullptr;
    }

    RecursiveMutex cacheLock;
    Mutex mediaboxLock;
    Vec<ImagePage*> pageCache;
    Vec<ImagePageInfo*> pageInfos;
    Str sourceData;
    virtual Str GetSourceData() const { return sourceData; }

    // root mupdf context. Each thread that calls into mupdf gets its own
    // cloned context via Ctx() -- mupdf's per-context setjmp/error stack
    // is NOT thread-safe (concurrent fz_try would clobber each other's
    // jmp_buf and fz_throw would longjmp into a stale stack frame). Cloned
    // contexts share the underlying allocator/store/etc via refcounts.
    fz_context* fz_ctx = nullptr;
    struct ThreadCtx {
        ThreadId threadID;
        fz_context* ctx;
    };
    Vec<ThreadCtx> threadCtxs;
    Mutex threadCtxsLock;

    fz_context* Ctx();
    void EnsurePixmap(ImagePage* page, int pageNo, PixmapDecode decode);

    PointF TransformPoint(PointF pt, int pageNo, float zoom, int rotation, bool inverse);

    virtual Pixmap* LoadPixmapForPage(int pageNo, bool& deleteAfterUse) = 0;
    // Optional: load the page as an fz_image (encoded form, lazy decode).
    // RenderPage then asks mupdf to decode the JPEG at near-target scale on
    // each render -- much cheaper than decoding at full resolution and
    // scaling down. Default impl uses GetImageData + fz_new_image_from_buffer,
    // which works for any single-frame format mupdf understands (JPEG, PNG,
    // BMP, etc.). Subclasses can override to return nullptr (forcing the
    // GDI+ path) for cases mupdf can't handle -- e.g. multi-frame TIFFs.
    virtual fz_image* LoadFzImageForPage(fz_context* ctx, int pageNo);
    virtual RectF LoadMediabox(int pageNo) = 0;
    // Takes over the mediaboxes src has already loaded. On an archive-backed
    // engine each one costs an archive open plus a partial extract of the
    // entry, so a clone that starts empty repeats all of that work. Call from
    // Clone() right after creating the copy.
    void CopyMediaboxesFrom(EngineImages* src);
    // Returns a non-owning view into engine-owned storage; the caller must
    // not free. Bytes stay valid until the engine is destroyed.
    virtual Str GetImageData(int pageNo) = 0;
    virtual TempStr GetImagePathTemp(int /*pageNo*/) { return {}; }
    // Uncompressed image bytes for pageNo when known without decoding (-1 unknown).
    virtual i64 GetImageByteSize(int pageNo);

    ImagePage* GetPage(int pageNo, bool tryOnly = false);
    void DropPage(ImagePage* page, bool forceRemove);

    RectF PageContentBox(int pageNo, RenderTarget target) override;
    void GetImageProperties(int pageNo, Props& propsOut);
};

// Live engines. Cache trimming holds this lock, so ~EngineImages can't free under it.
static RecursiveMutex gImageEnginesLock;
static Vec<EngineImages*> gImageEngines;

EngineImages::EngineImages() {
    {
        ScopedRecursiveMutex scope(&gImageEnginesLock);
        VecAppend(gImageEngines, this);
    }

    kind = kindEngineImage;

    preferredLayout = PageLayout();
    preferredLayout.nonContinuous = true;
    isImageCollection = true;

    fz_ctx = fz_new_context_windows();
}

fz_context* EngineImages::Ctx() {
    ThreadId tid = GetCurrentThreadId();
    {
        ScopedMutex scope(&threadCtxsLock);
        for (auto& tc : threadCtxs) {
            if (tc.threadID == tid) {
                return tc.ctx;
            }
        }
    }
    // clone outside the lock to avoid blocking other threads.
    // safe because only the current thread can register an entry for its own tid.
    fz_context* newCtx = fz_clone_context(fz_ctx);
    if (!newCtx) {
        return fz_ctx; // last-resort fallback; caller will serialize on the root
    }
    {
        ScopedMutex scope(&threadCtxsLock);
        VecAppend(threadCtxs, {tid, newCtx});
    }
    return newCtx;
}

EngineImages::~EngineImages() {
    // logged so a leaked engine can be identified: its creation is logged by
    // CreateEngineImageFromFile et al. but this line will be missing
    logf("~EngineImages: '%s'\n", FilePath());
    {
        ScopedRecursiveMutex scope(&gImageEnginesLock);
        VecRemove(gImageEngines, this);
    }

    cacheLock.Lock();
    while (len(pageCache) > 0) {
        ImagePage* lastPage = VecLast(pageCache);
        ReportIf(lastPage->refs != 1);
        DropPage(lastPage, true);
    }
    DeleteVecMembers(pageInfos);
    cacheLock.Unlock();

    // Drop pages before per-thread contexts: DropPage() may need Ctx() to
    // release a page's fz_image, and dropping clones first can make it create
    // a replacement context during destruction.
    for (auto& tc : threadCtxs) {
        logf("EngineImages::~EngineImages: tc.ctx = %p\n", tc.ctx);
        fz_drop_context(tc.ctx);
    }
    VecReset(threadCtxs);

    if (fz_ctx) {
        fz_drop_context_windows(fz_ctx);
    }
    str::Free(sourceData);
}

struct FzDecodeDst {
    fz_colorspace* colorspace = nullptr;
    fz_context* ctx = nullptr;
    fz_pixmap* pix = nullptr;
};

static u8* AllocFzDecodeDst(void* user, int dx, int dy, bool hasAlpha, int* stride) {
    auto* d = (FzDecodeDst*)user;
    fz_context* ctx = d->ctx;
    // must not throw: we're called from inside the decoder
    fz_try(ctx) {
        d->pix = fz_new_pixmap(ctx, d->colorspace, dx, dy, nullptr, hasAlpha ? 1 : 0);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return nullptr;
    }
    *stride = (int)d->pix->stride;
    return d->pix->samples;
}

// fz_pixmap with alpha must be premultiplied; decoders give straight alpha
static void PremultiplyRgba(fz_pixmap* pix) {
    for (int y = 0; y < pix->h; y++) {
        u8* p = pix->samples + ((size_t)y * pix->stride);
        for (int x = 0; x < pix->w; x++, p += 4) {
            int a = p[3];
            if (a == 255) {
                continue;
            }
            p[0] = (u8)(((p[0] * a) + 127) / 255);
            p[1] = (u8)(((p[1] * a) + 127) / 255);
            p[2] = (u8)(((p[2] * a) + 127) / 255);
        }
    }
}

typedef bool (*DecodeIntoFn)(Str, DecodeDstAllocFn, void*);

// LoadFzImageForPage decodes these itself, so EngineImage mustn't also decode
// them on open (#6245)
static bool DecodedByFzDecoder(FileType kind) {
    return FileType::Jxl == kind || FileType::Webp == kind;
}

// For formats mupdf can't decode (JPEG XL, WebP): decode into an fz_pixmap so
// the page takes the same render/scale path as JPEG/PNG pages.
static fz_image* FzImageFromDecoder(fz_context* ctx, Str data, DecodeIntoFn decode, fz_colorspace* cs) {
    FzDecodeDst dst;
    dst.ctx = ctx;
    dst.colorspace = cs;
    fz_image* img = nullptr;
    fz_var(img);
    fz_try(ctx) {
        if (decode(data, AllocFzDecodeDst, &dst)) {
            if (dst.pix->alpha) {
                PremultiplyRgba(dst.pix);
            }
            img = fz_new_image_from_pixmap(ctx, dst.pix, nullptr);
        }
    }
    fz_always(ctx) {
        fz_drop_pixmap(ctx, dst.pix);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        img = nullptr;
    }
    return img;
}

// Wrap the page's raw image bytes in an fz_image for lazy mupdf decoding.
// The actual JPEG/PNG decode happens later in RenderPage at near-target
// scale, much cheaper than decoding at full resolution up front.
fz_image* EngineImages::LoadFzImageForPage(fz_context* ctx, int pageNo) {
    // these are binary bytes and formats like JP2 legitimately start with a 0 byte
    Str data = GetImageData(pageNo);
    if (len(data) == 0) {
        return nullptr;
    }
    // Prefer PixmapFromData / LoadPixmapForPage over mupdf for formats where a
    // dedicated path is faster and we do not need mupdf's scaled JPEG decode:
    //   HEIC/AVIF→ Debug: heicdec then WIC; Release: WIC then heicdec
    FileType kind = GuessFileTypeFromData(data);
    if (FileType::Heic == kind || FileType::Avif == kind || FileType::Ico == kind) {
        return nullptr;
    }
    // nullptr (e.g. EXIF-rotated WebP) falls back to PixmapFromData
    if (FileType::Jxl == kind) {
        return FzImageFromDecoder(ctx, data, jxl::DecodeBgrInto, fz_device_bgr(ctx));
    }
    if (FileType::Webp == kind) {
        return FzImageFromDecoder(ctx, data, webp::DecodeRgbInto, fz_device_rgb(ctx));
    }
    fz_image* img = nullptr;
    fz_buffer* buf = nullptr;
    fz_var(buf);
    fz_var(img);
    fz_try(ctx) {
        // fz_new_buffer_from_copied_data takes ownership of the copy; the
        // resulting fz_image keeps a ref to the buffer, so it's safe to drop
        // the local buffer ref in fz_always.
        buf = fz_new_buffer_from_copied_data(ctx, (u8*)data.s, (size_t)data.len);
        img = fz_new_image_from_buffer(ctx, buf);
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        img = nullptr;
    }
    return img;
}

// partial: data is only the first kImageSizeFromDataPartialSize bytes of the
// file, so only the header parse can work. The decoders below need the whole
// image, and running them on a truncated buffer costs a full (failing) decode
// attempt. Callers that pass partial=true fall back to a full read instead.
static Size ImageSizeFromDataPortable(Str data, bool partial = false) {
    if (len(data) == 0) {
        return {};
    }

    // cheap: size parsed from image headers (orientation already applied);
    // for multi-image files (animated GIF, multi-page TIFF) use the first
    // image's size
    FileTypeInfo fti = GuessFileInfoFromData(data);
    Size headerSize;
    if (fti.hasImageSize) {
        headerSize = Size(fti.imageDx, fti.imageDy);
    } else if (fti.imageSizes) {
        headerSize = fti.imageSizes[0];
    }
    FreeFileTypeInfo(&fti);
    if (!headerSize.IsEmpty()) {
        return headerSize;
    }
    if (partial) {
        return {};
    }

    Size res;
    fz_context* ctx = fz_new_context_windows();
    if (!ctx) {
        return {};
    }
    fz_buffer* buf = nullptr;
    fz_image* img = nullptr;
    fz_var(buf);
    fz_var(img);
    fz_try(ctx) {
        buf = fz_new_buffer_from_shared_data(ctx, (const u8*)data.s, (size_t)data.len);
        img = fz_new_image_from_buffer(ctx, buf);
        res = Size(img->w, img->h);
        uint8_t orientation = img->orientation;
        if (orientation != 0 && (orientation & 1) == 0) {
            std::swap(res.dx, res.dy);
        }
    }
    fz_always(ctx) {
        fz_drop_image(ctx, img);
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        res = {};
    }
    fz_drop_context_windows(ctx);
    if (!res.IsEmpty()) {
        return res;
    }

    Pixmap* pixmap = PixmapFromData(data);
    if (pixmap) {
        res = Size(pixmap->width, pixmap->height);
        FreePixmap(pixmap);
    }
    return res;
}

RectF EngineImages::PageMediabox(int pageNo) {
    if (ReportIf(pageNo < 1 || pageNo > len(pageInfos))) {
        return {};
    }
    ImagePageInfo* pi = pageInfos[pageNo - 1];
    {
        ScopedMutex scope(&mediaboxLock);
        if (pi->state == PageInfoState::Known) {
            return pi->mediabox;
        }
    }

    // Loading can take the image cache lock. Keep that outside publication.
    RectF mediabox = LoadMediabox(pageNo);
    ScopedMutex scope(&mediaboxLock);
    if (pi->state == PageInfoState::Unknown) {
        pi->mediabox = mediabox;
        pi->state = PageInfoState::Known;
    }
    return pi->mediabox;
}

void EngineImages::CopyMediaboxesFrom(EngineImages* src) {
    if (!src || pageCount != src->pageCount) {
        // different documents: the file changed on disk between the two opens
        return;
    }
    ScopedMutex scope(&src->mediaboxLock);
    for (int i = 0; i < pageCount; i++) {
        ImagePageInfo* from = src->pageInfos[i];
        if (from->state != PageInfoState::Known) {
            continue;
        }
        pageInfos[i]->mediabox = from->mediabox;
        pageInfos[i]->state = PageInfoState::Known;
    }
}

static Pixmap* CopyBgrPixmap(fz_pixmap* bgr) {
    auto fmt = bgr->n == 3 ? PixmapFormat::BGR8 : PixmapFormat::BGRA8;
    Pixmap* res = AllocPixmap(bgr->w, bgr->h, fmt, bgr->alpha != 0);
    if (res) {
        res->xres = (float)bgr->xres;
        res->yres = (float)bgr->yres;
        CopyPixmapRows(res, bgr->samples, (int)bgr->stride);
    }
    return res;
}

static Pixmap* FzPixmapToPixmap(fz_context* ctx, fz_pixmap* pixmap) {
    // JPEG XL can decode in display order. Scaling preserves that order.
    if (pixmap->colorspace == fz_device_bgr(ctx) && pixmap->n == 3 + pixmap->alpha) {
        return CopyBgrPixmap(pixmap);
    }
    fz_pixmap* bgr = nullptr;
    fz_var(bgr);
    fz_try(ctx) {
        bgr = fz_convert_pixmap(ctx, pixmap, fz_device_bgr(ctx), nullptr, nullptr, fz_default_color_params, 1);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return nullptr;
    }
    if (!bgr || !bgr->samples) {
        if (bgr) {
            fz_drop_pixmap(ctx, bgr);
        }
        return nullptr;
    }

    Pixmap* res = CopyBgrPixmap(bgr);
    fz_drop_pixmap(ctx, bgr);
    return res;
}

static bool FzImageTooBigToFullyDecode(const fz_image* img) {
    if (!img || img->w <= 0 || img->h <= 0) {
        return false;
    }
    int n = img->n > 0 ? img->n : 4;
    return (i64)img->w * img->h * std::max(n, 4) > kMaxDecodedPixmapBytes;
}

// Shrink a get_pixmap CTM size so mupdf picks an l2factor whose decoded
// RGB pixmap stays under FZ_MAX_SAMPLES and our BGRA budget. A 39137x22279
// JPEG at 100% would otherwise decode full-res and throw "Overly large image".
static void CapFzImageDecodeSize(const fz_image* img, int* w, int* h) {
    if (!img || !w || !h || *w < 1 || *h < 1) {
        return;
    }
    int n = img->n > 0 ? img->n : 3;
    i64 maxBytes = kMaxDecodedPixmapBytes;
    i64 maxSamples = std::min(maxBytes, (i64)(1 << 29));
    i64 iw = img->w > 0 ? img->w : *w;
    i64 ih = img->h > 0 ? img->h : *h;
    int l2 = 0;
    for (; l2 < 6; l2++) {
        i64 dw = (iw + (1LL << l2) - 1) >> l2;
        i64 dh = (ih + (1LL << l2) - 1) >> l2;
        i64 rgb = dw * dh * n;
        i64 bgra = dw * dh * 4;
        if (rgb <= maxSamples && bgra <= maxBytes && dw * n < (INT_MAX / 2)) {
            break;
        }
    }
    i64 maxW = (iw + (1LL << l2) - 1) >> l2;
    i64 maxH = (ih + (1LL << l2) - 1) >> l2;
    // mupdf increments l2 while img>>(l2+1) >= req+2, so leave slack
    int capW = (int)std::max((i64)1, maxW - 4);
    int capH = (int)std::max((i64)1, maxH - 4);
    if (*w > capW) {
        *w = capW;
    }
    if (*h > capH) {
        *h = capH;
    }
}

// MuPDF decodes the image as stored and leaves its orientation to the caller:
// a JPEG with EXIF orientation 6 came out sideways in its upright page (#6470)
static Pixmap* FzImageToPixmap(fz_context* ctx, fz_image* img) {
    if (FzImageTooBigToFullyDecode(img)) {
        return nullptr;
    }
    fz_pixmap* pixmap = nullptr;
    fz_var(pixmap);
    fz_try(ctx) {
        pixmap = fz_get_pixmap_from_image(ctx, img, nullptr, nullptr, nullptr, nullptr);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return nullptr;
    }
    if (!pixmap) {
        return nullptr;
    }
    Pixmap* res = FzPixmapToPixmap(ctx, pixmap);
    fz_drop_pixmap(ctx, pixmap);
    return PixmapApplyExifOrientation(res, FzOrientationToExif(img->orientation));
}

static inline int ClampInt(int v, int minVal, int maxVal) {
    return std::min(std::max(v, minVal), maxVal);
}

static void GetPixmapPixelBgra(const Pixmap* pixmap, int x, int y, u8* bgra) {
    int bpp = PixmapBytesPerPixel(pixmap->format);
    const u8* src = pixmap->data + ((size_t)y * pixmap->stride) + ((size_t)x * bpp);
    u8 r, g, b, a;
    if (pixmap->format == PixmapFormat::RGBA8) {
        r = src[0];
        g = src[1];
        b = src[2];
        a = src[3];
    } else {
        b = src[0];
        g = src[1];
        r = src[2];
        a = pixmap->format == PixmapFormat::BGR8 ? 255 : src[3];
    }

    if (a < 255) {
        if (pixmap->premultiplied) {
            b = (u8)std::min(255, b + (255 - a));
            g = (u8)std::min(255, g + (255 - a));
            r = (u8)std::min(255, r + (255 - a));
        } else {
            b = (u8)(((b * a) + (255 * (255 - a))) / 255);
            g = (u8)(((g * a) + (255 * (255 - a))) / 255);
            r = (u8)(((r * a) + (255 * (255 - a))) / 255);
        }
    }
    bgra[0] = b;
    bgra[1] = g;
    bgra[2] = r;
    bgra[3] = 255;
}

static uint32_t GetPixmapPixelRgbKey(const Pixmap* pixmap, int x, int y) {
    u8 bgra[4];
    GetPixmapPixelBgra(pixmap, x, y, bgra);
    uint32_t rgb = (bgra[2] << 16) | (bgra[1] << 8) | bgra[0];
    return rgb & (~0x070707U);
}

// Print and export targets have to be opaque - paper is white, and an exported
// bitmap has nowhere to get a backdrop from - so their pages are composited onto
// white here. Only the canvas asks for keepAlpha, because it paints the document
// background (a colour, or the checkered pattern) before drawing the page over
// it. mupdf's alpha is premultiplied, so over-white is c + (255 - a). (#5844)
static Pixmap* FinishRenderedPage(Pixmap* pix, bool keepAlpha) {
    if (!pix || keepAlpha || !pix->hasAlpha || pix->format != PixmapFormat::BGRA8 || !pix->data) {
        return pix;
    }
    for (int y = 0; y < pix->height; y++) {
        u8* d = pix->data + ((size_t)y * pix->stride);
        for (int x = 0; x < pix->width; x++, d += 4) {
            u8 a = d[3];
            if (a == 255) {
                continue;
            }
            if (pix->premultiplied) {
                d[0] = (u8)std::min(255, d[0] + (255 - a));
                d[1] = (u8)std::min(255, d[1] + (255 - a));
                d[2] = (u8)std::min(255, d[2] + (255 - a));
            } else {
                d[0] = (u8)(((d[0] * a) + (255 * (255 - a))) / 255);
                d[1] = (u8)(((d[1] * a) + (255 * (255 - a))) / 255);
                d[2] = (u8)(((d[2] * a) + (255 * (255 - a))) / 255);
            }
            d[3] = 255;
        }
    }
    pix->premultiplied = false;
    pix->hasAlpha = false;
    return pix;
}

// Like GetPixmapPixelBgra() but keeps the alpha instead of compositing onto
// white, for the render path whose result is drawn over the page background.
static void GetPixmapPixelBgraKeepAlpha(const Pixmap* pixmap, int x, int y, u8* bgra) {
    int bpp = PixmapBytesPerPixel(pixmap->format);
    const u8* src = pixmap->data + ((size_t)y * pixmap->stride) + ((size_t)x * bpp);
    if (pixmap->format == PixmapFormat::RGBA8) {
        bgra[0] = src[2];
        bgra[1] = src[1];
        bgra[2] = src[0];
        bgra[3] = src[3];
        return;
    }
    bgra[0] = src[0];
    bgra[1] = src[1];
    bgra[2] = src[2];
    bgra[3] = pixmap->format == PixmapFormat::BGR8 ? 255 : src[3];
}

// mupdf may answer a subarea request with a different area: its cached full
// decode, or the subarea grown to the subsampling grid. The returned ctm maps
// the pixmap into the full page at reqW x reqH, so scale it into screen space
// and cut out the tile (discussion #6229). Returns nullptr if the tile isn't
// covered.
static fz_pixmap* ScaleDecodedToTile(fz_context* ctx, fz_pixmap* decoded, fz_matrix ctm, int reqW, int reqH,
                                     Rect mediaScreen, Rect screen) {
    float kx = (float)mediaScreen.dx / (float)reqW;
    float ky = (float)mediaScreen.dy / (float)reqH;
    // whole pixels: a fractional dest makes fz_scale_pixmap add alpha and
    // feather the edges, which shows as seams between tiles
    int x0 = (int)floorf((ctm.e * kx) + 0.5f);
    int y0 = (int)floorf((ctm.f * ky) + 0.5f);
    int x1 = (int)floorf(((ctm.e + ctm.a) * kx) + 0.5f);
    int y1 = (int)floorf(((ctm.f + ctm.d) * ky) + 0.5f);
    fz_irect tile;
    tile.x0 = screen.x - mediaScreen.x;
    tile.y0 = screen.y - mediaScreen.y;
    tile.x1 = tile.x0 + screen.dx;
    tile.y1 = tile.y0 + screen.dy;
    if (tile.x0 < x0 || tile.y0 < y0 || tile.x1 > x1 || tile.y1 > y1) {
        return nullptr;
    }
    fz_pixmap* res = fz_scale_pixmap(ctx, decoded, (float)x0, (float)y0, (float)(x1 - x0), (float)(y1 - y0), &tile);
    if (res && (res->w != screen.dx || res->h != screen.dy)) {
        fz_drop_pixmap(ctx, res);
        return nullptr;
    }
    return res;
}

Pixmap* EngineImages::RenderPage(RenderPageArgs& args) {
    auto pageNo = args.pageNo;
    auto* pageRect = args.pageRect;
    auto zoom = args.zoom;
    auto rotation = args.rotation;

    ImagePage* page = GetPage(pageNo);
    if (!page) {
        return nullptr;
    }

    auto timeStart = TimeGet();
    defer {
        auto dur = TimeSinceInMs(timeStart);
        if (dur > 300.f) {
            logf("EngineImages::RenderPage() in %.2f ms\n", dur);
        }
    };

    RectF mediabox = PageMediabox(pageNo);
    RectF pageRc = pageRect ? *pageRect : mediabox;
    // Image page space is pixels. A selection that went through CvtFromScreen
    // comes back ~0.499px off the grid, which enlarges the dest by 1px and
    // shifts the sample by half a pixel (issue #3434).
    if (pageRect) {
        pageRc.x = floorf(pageRc.x + 0.5f);
        pageRc.y = floorf(pageRc.y + 0.5f);
        pageRc.dx = floorf(pageRc.dx + 0.5f);
        pageRc.dy = floorf(pageRc.dy + 0.5f);
        if (pageRc.dx < 0) {
            pageRc.x += pageRc.dx;
            pageRc.dx = -pageRc.dx;
        }
        if (pageRc.dy < 0) {
            pageRc.y += pageRc.dy;
            pageRc.dy = -pageRc.dy;
        }
    }
    // A tile's pageRect is its screen pixel box mapped back to page space: round to
    // nearest to get that box back. Rounding the snapped pageRc outward came out 1px
    // bigger than the tile at many zooms, which missed the mupdf path (#6245).
    Rect screen = pageRect ? ToRect(Transform(*pageRect, pageNo, zoom, rotation))
                           : Transform(pageRc, pageNo, zoom, rotation).Round();
    if (screen.IsEmpty()) {
        DropPage(page, false);
        return nullptr;
    }

    // Mupdf path: rotation 0 + cached fz_image. CTM is the *full page* at the
    // current zoom (not the tile dest), so JPEG 1/2, 1/4, 1/8 downsampling
    // kicks in. Tiles pass a subarea; huge images cap the request so a
    // full-res pixmap cannot exceed FZ_MAX_SAMPLES ("Overly large image").
    uint8_t fzOrientation = page->img ? page->img->orientation : 0;
    bool needsExifOrientation = fzOrientation != 0 && fzOrientation != 1;
    if (page->img && rotation == 0 && !page->failedToLoad && !needsExifOrientation) {
        Rect mediaScreen = Transform(mediabox, pageNo, zoom, rotation).Round();
        bool isFullPage = (mediaScreen.dx == screen.dx && mediaScreen.dy == screen.dy);
        fz_context* ctx = Ctx();
        Pixmap* result = nullptr;
        fz_pixmap* decoded = nullptr;
        fz_pixmap* scaled = nullptr;
        fz_var(decoded);
        fz_var(scaled);
        int reqW = mediaScreen.dx > 0 ? mediaScreen.dx : screen.dx;
        int reqH = mediaScreen.dy > 0 ? mediaScreen.dy : screen.dy;
        if (reqW < 1) {
            reqW = 1;
        }
        if (reqH < 1) {
            reqH = 1;
        }
        CapFzImageDecodeSize(page->img, &reqW, &reqH);
        fz_matrix ctm = fz_scale((float)reqW, (float)reqH);
        fz_irect subarea;
        fz_irect* subPtr = nullptr;
        if (!isFullPage && pageRect) {
            subarea.x0 = (int)pageRc.x;
            subarea.y0 = (int)pageRc.y;
            subarea.x1 = (int)(pageRc.x + pageRc.dx);
            subarea.y1 = (int)(pageRc.y + pageRc.dy);
            if (subarea.x0 < 0) {
                subarea.x0 = 0;
            }
            if (subarea.y0 < 0) {
                subarea.y0 = 0;
            }
            if (subarea.x1 > page->img->w) {
                subarea.x1 = page->img->w;
            }
            if (subarea.y1 > page->img->h) {
                subarea.y1 = page->img->h;
            }
            if (subarea.x1 > subarea.x0 && subarea.y1 > subarea.y0) {
                subPtr = &subarea;
            }
        }
        fz_try(ctx) {
            int dw = 0, dh = 0;
            decoded = fz_get_pixmap_from_image(ctx, page->img, subPtr, &ctm, &dw, &dh);
            if (decoded && !subPtr && (decoded->w != screen.dx || decoded->h != screen.dy)) {
                scaled = fz_scale_pixmap(ctx, decoded, 0, 0, (float)screen.dx, (float)screen.dy, nullptr);
            }
            if (decoded && subPtr) {
                scaled = ScaleDecodedToTile(ctx, decoded, ctm, reqW, reqH, mediaScreen, screen);
            }
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
        }
        if (subPtr && !scaled) {
            // decoded area doesn't cover the tile; use the Pixmap path below
            fz_drop_pixmap(ctx, decoded);
            decoded = nullptr;
        }
        fz_pixmap* final = scaled ? scaled : decoded;
        if (final) {
            result = FzPixmapToPixmap(ctx, final);
            if (result) {
                result->hasAlpha = result->format == PixmapFormat::BGRA8;
            }
        }
        if (scaled) {
            fz_drop_pixmap(ctx, scaled);
        }
        if (decoded) {
            fz_drop_pixmap(ctx, decoded);
        }
        if (result) {
            DropPage(page, false);
            return FinishRenderedPage(result, args.keepAlpha);
        }
        // Huge images cannot fall through to a full-res pixmap
        if (FzImageTooBigToFullyDecode(page->img)) {
            logf("EngineImages::RenderPage: scaled decode failed for huge image page %d\n", pageNo);
            DropPage(page, false);
            return nullptr;
        }
    }

    // A rotated JPEG XL page already has a full BGR raster. Borrow it
    // until DropPage instead of decoding again or caching a second copy.
    Pixmap view;
    Pixmap* src = nullptr;
    if (page->img && rotation != 0 && !needsExifOrientation) {
        fz_context* ctx = Ctx();
        fz_pixmap* tile = fz_pixmap_image_tile(ctx, (fz_pixmap_image*)page->img);
        if (tile && tile->colorspace == fz_device_bgr(ctx) && tile->n == 3 + tile->alpha && tile->stride > 0 &&
            tile->stride <= INT_MAX) {
            view.width = tile->w;
            view.height = tile->h;
            view.stride = (int)tile->stride;
            view.format = tile->alpha ? PixmapFormat::BGRA8 : PixmapFormat::BGR8;
            view.premultiplied = tile->alpha != 0;
            view.data = tile->samples;
            src = &view;
        }
    }
    if (!src) {
        EnsurePixmap(page, pageNo, PixmapDecode::SmallOnly);
        src = page->pixmap;
    }
    if (page->failedToLoad || !src || !src->data) {
        // the image in the archive is corrupt / of an unsupported format. Fail
        // the render instead of handing back a blank page: the caller marks the
        // page as failed and the canvas says "Couldn't render page N", where a
        // blank page just looked like an empty (black) page of the comic (#2199)
        logf("EngineImages::RenderPage: no image data for page %d, failing the render\n", pageNo);
        DropPage(page, false);
        return nullptr;
    }

#if OS_WIN
    // read before DropPage() below, which can free page->pixmap, i.e. src
    bool srcHasAlpha = src->format == PixmapFormat::BGRA8;

    // High-quality scale via GDI+ bicubic. The old per-pixel nearest-neighbor
    // path looked blocky for Pixmap-only formats (HEIC/AVIF/WebP/JXL) whenever
    // zoom != 100%. Rotation still uses the fallback below (rare for images).
    if (NormalizeRotation(rotation) == 0 && screen.dx > 0 && screen.dy > 0) {
        Gdiplus::Bitmap* srcBmp = WrapPixmapGdiplus(src);
        if (srcBmp) {
            // Draw into the final premultiplied buffer. Reading a GDI+
            // bitmap back as straight ARGB copies and unpremultiplies it.
            Pixmap* result = AllocPixmap(screen.dx, screen.dy, PixmapFormat::BGRA8, true);
            auto* dstBmp = result ? WrapPixmapGdiplus(result) : nullptr;
            bool drawn = false;
            if (dstBmp && dstBmp->GetLastStatus() == Gdiplus::Ok) {
                Gdiplus::Graphics g(dstBmp);
                g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                // HighQuality/Half offsets samples by -0.5px, so a 1:1 or
                // integer-scaled image lands a half-pixel off and looks
                // fuzzy (issue #3434). None keeps the image on the pixel grid.
                g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeNone);
                // start transparent, not white: the transparent parts of the
                // image have to stay transparent so the canvas can put the
                // document background behind them (#5844)
                g.Clear(Gdiplus::Color(0, 0, 0, 0));
                // pageRc is in page-pixel coords; screen is the zoomed dest size.
                Gdiplus::RectF dest(0, 0, (float)screen.dx, (float)screen.dy);
                // Bicubic samples outside the source rect. Without a wrap mode
                // GDI+ treats those samples as transparent, so the edge pixels
                // composite toward the cleared dest and show as a 1-2px dark
                // seam when comic pages sit on the black canvas at PageSpacing
                // 0 0 (issue #6018).
                Gdiplus::ImageAttributes imgAttrs;
                imgAttrs.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
                drawn = g.DrawImage(srcBmp, dest, pageRc.x, pageRc.y, pageRc.dx, pageRc.dy, Gdiplus::UnitPixel,
                                    &imgAttrs) == Gdiplus::Ok;
            }
            delete dstBmp;
            delete srcBmp;
            if (drawn) {
                DropPage(page, false);
                result->hasAlpha = srcHasAlpha;
                return FinishRenderedPage(result, args.keepAlpha);
            }
            FreePixmap(result);
        }
    }

#endif

    // Fallback: nearest-neighbor (rotation, non-Windows, or GDI+ failure).
    Pixmap* result = AllocPixmap(screen.dx, screen.dy, PixmapFormat::BGRA8, true);
    if (!result) {
        DropPage(page, false);
        return nullptr;
    }
    // start fully transparent: pixels outside the media box (a rotated page
    // doesn't fill its bounding box) and the transparent parts of the image
    // both have to let the document background through (#5844)
    memset(result->data, 0, (size_t)result->stride * (size_t)result->height);
    result->hasAlpha = true;

    // At right angles each source coordinate depends on just one screen
    // axis. Use the same pixel centers and rounding as TransformPoint, but
    // compute the column mapping once per tile and the row once per line.
    RectF box = PageMediabox(pageNo);
    bool swap = rotation % 180 != 0;
    AutoFree<int> columns(AllocArray<int>(screen.dx));
    if (!columns) {
        FreePixmap(result);
        DropPage(page, false);
        return nullptr;
    }
    for (int x = 0; x < screen.dx; x++) {
        PointF p = TransformPagePoint(PointF((float)(screen.x + x) + 0.5f, 0), box.Size(), zoom, rotation,
                                      TransformDir::ToPage);
        float v = swap ? p.y : p.x;
        int limit = swap ? src->height : src->width;
        columns[x] = v >= 0 && v < (swap ? box.dy : box.dx) ? ClampInt((int)v, 0, limit - 1) : -1;
    }
    for (int y = 0; y < screen.dy; y++) {
        PointF p = TransformPagePoint(PointF(0, (float)(screen.y + y) + 0.5f), box.Size(), zoom, rotation,
                                      TransformDir::ToPage);
        float v = swap ? p.x : p.y;
        if (v < 0 || v >= (swap ? box.dx : box.dy)) {
            continue;
        }
        int row = ClampInt((int)v, 0, (swap ? src->width : src->height) - 1);
        u8* dst = result->data + ((size_t)y * result->stride);
        for (int x = 0; x < screen.dx; x++, dst += 4) {
            int col = columns[x];
            if (col >= 0) {
                GetPixmapPixelBgraKeepAlpha(src, swap ? row : col, swap ? col : row, dst);
            }
        }
    }
    result->premultiplied = src->premultiplied;
    DropPage(page, false);
    return FinishRenderedPage(result, args.keepAlpha);
}

PointF EngineImages::TransformPoint(PointF pt, int pageNo, float zoom, int rotation, bool inverse) {
    TransformDir dir = inverse ? TransformDir::ToPage : TransformDir::ToScreen;
    if (zoom <= 0) {
        return TransformPagePoint(pt, {}, zoom, rotation, dir);
    }
    // Rotation 0 only scales. Don't force-load the media box: continuous
    // fit-width used to call Transform for every page, and LoadMediabox on a
    // comic archive extracts that page.
    SizeF page;
    if (NormalizeRotation(rotation) != 0) {
        page = PageMediabox(pageNo).Size();
    }
    return TransformPagePoint(pt, page, zoom, rotation, dir);
}

RectF EngineImages::Transform(const RectF& rect, int pageNo, float zoom, int rotation, bool inverse) {
    PointF tl = TransformPoint(rect.TL(), pageNo, zoom, rotation, inverse);
    PointF br = TransformPoint(rect.BR(), pageNo, zoom, rotation, inverse);
    RectF res = RectF::FromXY(tl, br);
    // try to undo rounding errors caused by a rotation
    // (necessary correction determined by experimentation)
    if (rotation != 0) {
        res.Inflate(-0.01f, -0.01f);
    }
    return res;
}

// don't delete the result
Vec<IPageElement*> EngineImages::GetElements(int pageNo) {
    if (ReportIf(pageNo < 1 || pageNo > len(pageInfos))) {
        return Vec<IPageElement*>();
    }
    auto* pi = pageInfos[pageNo - 1];
    if (pi->hasImageElement) {
        return pi->allElements;
    }
    auto mbox = PageMediabox(pageNo);

    pi->imageElement.pageNo = pageNo;
    pi->imageElement.rect = RectF(0, 0, mbox.dx, mbox.dy);
    pi->imageElement.imageID = pageNo;
    VecAppend(pi->allElements, &pi->imageElement);
    pi->hasImageElement = true;
    return pi->allElements;
}

// don't delete the result
IPageElement* EngineImages::GetElementAtPos(int pageNo, PointF pt) {
    if (!PageMediabox(pageNo).Contains(pt)) {
        return nullptr;
    }
    auto els = GetElements(pageNo);
    if (len(els) == 0) {
        return nullptr;
    }
    return els[0];
}

RenderedBitmap* EngineImages::GetImageForPageElement(IPageElement* pel) {
#if !OS_WIN
    (void)pel;
    return nullptr;
#else
    ReportIf(pel->GetKind() != kindPageElementImage);
    auto* ipel = (PageElementImage*)pel;
    int pageNo = ipel->pageNo;
    auto* page = GetPage(pageNo);
    if (!page || page->failedToLoad) {
        if (page) {
            DropPage(page, false);
        }
        return nullptr;
    }

    EnsurePixmap(page, pageNo, PixmapDecode::AllowHuge);
    if (!page->pixmap) {
        DropPage(page, false);
        return nullptr;
    }

    Pixmap* pixmap = ClonePixmap(page->pixmap);
    DropPage(page, false);
    return RenderedBitmapFromPixmap(pixmap);
#endif
}

Str EngineImages::GetImageDataForPageElement(IPageElement* pel) {
    if (!pel || pel->GetKind() != kindPageElementImage) {
        return {};
    }
    return str::Dup(GetImageData(pel->GetPageNo()));
}

Str EngineImages::GetFileData() {
    Str path = FilePath();
    if (path) {
        return file::ReadFile(path);
    }
    return str::Dup(GetSourceData());
}

i64 EngineImages::GetImageByteSize(int pageNo) {
    TempStr path = GetImagePathTemp(pageNo);
    if (path && file::Exists(path)) {
        return file::GetSize(path);
    }
    return -1;
}

bool EngineImages::SaveFileAs(Str dstPath) {
    return SaveFileOrData(FilePath(), GetSourceData(), dstPath);
}

enum class ImagePageTrim {
    Check,
    Free,
};

// o comes from an unlocked snapshot: don't touch its engine or page until found
// in the live lists. A page out of pageCache only has refs of its users, not ours.
// Trimming is best-effort, so busy locks skip the page rather than risk a deadlock.
static bool TrimImagePage(CachedObject* o, ImagePageTrim action) {
    auto* page = (ImagePage*)o->id;
    auto* eng = (EngineImages*)o->engine;
    if (!gImageEnginesLock.TryLock()) {
        return false;
    }
    defer {
        gImageEnginesLock.Unlock();
    };
    if (!VecContains(gImageEngines, eng) || !eng->cacheLock.TryLock()) {
        return false;
    }
    defer {
        eng->cacheLock.Unlock();
    };

    if (!VecContains(eng->pageCache, page) || !IsCurrentCachedObject(o) || page->loading ||
        AtomicIntGet(&page->refs) > 1) {
        return false;
    }
    if (!page->ownPixmap || !page->pixmap) {
        return false;
    }
    if (action == ImagePageTrim::Free) {
        eng->DropPage(page, true);
    }
    return true;
}

static bool ImagePageCanFree(WindowTab* /*currTab*/, CachedObject* o) {
    return TrimImagePage(o, ImagePageTrim::Check);
}

static bool ImagePageFree(WindowTab* /*currTab*/, CachedObject* o) {
    return TrimImagePage(o, ImagePageTrim::Free);
}

ImagePage* EngineImages::GetPage(int pageNo, bool tryOnly) {
    ImagePage* result = nullptr;
    bool isLoader = false;
    bool waitForLoad = false;

    {
        ScopedRecursiveMutex scope(&cacheLock);

        for (int i = 0; i < len(pageCache); i++) {
            if (pageCache[i]->pageNo == pageNo) {
                result = pageCache[i];
                break;
            }
        }
        if (!result && tryOnly) {
            return {};
        }

        if (!result) {
            // TODO: drop most memory intensive pages first
            if (len(pageCache) >= kMaxImagePageCache) {
                ReportIf(len(pageCache) != kMaxImagePageCache);
                DropPage(VecLast(pageCache), true);
            }
            // insert a loading placeholder; do the actual decode without
            // holding cacheLock so other threads can keep using the cache
            result = new ImagePage(pageNo, nullptr);
            result->loading = true;
            VecInsertAt(pageCache, 0, result);
            isLoader = true;
        } else if (result != pageCache[0]) {
            // keep the list Most Recently Used first
            VecRemove(pageCache, result);
            VecInsertAt(pageCache, 0, result);
        }

        waitForLoad = !isLoader;
        // ++ under lock: prevents racing with eviction that would otherwise
        // delete the page between our lookup and our ref bump.
        AtomicIntInc(&result->refs);
    }

    if (isLoader) {
        // Slow path: load without cacheLock held. The page is pinned
        // (refs >= 2) so it can't be deleted under us, even if some other
        // thread evicts it from the cache while we're working.
        // Try the mupdf image path first (lazy decode at render time at near-
        // target scale); fall back to Pixmap if the subclass opts out
        // or mupdf can't handle the format.
        fz_image* img = LoadFzImageForPage(Ctx(), pageNo);
        Pixmap* pixmap = nullptr;
        bool ownPixmap = true;
        if (!img) {
            pixmap = LoadPixmapForPage(pageNo, ownPixmap);
        }
        {
            ScopedRecursiveMutex scope(&cacheLock);
            result->img = img;
            result->pixmap = pixmap;
            result->ownPixmap = ownPixmap;
            if (!img && !pixmap) {
                result->failedToLoad = true;
            }
        }
        if (pixmap && ownPixmap) {
            CachedObject o{};
            o.id = (uintptr_t)result;
            o.size = (u64)PixmapByteSize(pixmap);
            o.kind = kindCachedImage;
            o.pageNo = result->pageNo;
            o.engine = this;
            o.canFree = ImagePageCanFree;
            o.free = ImagePageFree;
            DidAllocateCachedObject(&o);
        }
        {
            ScopedMutex scope(&result->loadLock);
            result->loading = false;
            result->loaded.WakeAll();
        }
    } else if (waitForLoad) {
        // Another thread is decoding this same page; wait for it to finish.
        ScopedMutex scope(&result->loadLock);
        while (result->loading) {
            result->loaded.Wait(&result->loadLock);
        }
    }

    return result;
}

void EngineImages::DropPage(ImagePage* page, bool forceRemove) {
    int newRefs = AtomicIntDec(&page->refs);
    ReportIf(newRefs < 0);

    // common case: ref still held by someone (typically the cache) -- no lock,
    // no removal, just return. This is the hot path during render workloads.
    if (newRefs > 0 && !forceRemove) {
        return;
    }

    {
        ScopedRecursiveMutex scope(&cacheLock);
        // pageCache.Remove is a no-op if the page was already evicted earlier
        VecRemove(pageCache, page);
    }

    if (newRefs == 0) {
        UnregisterCachedObject((uintptr_t)page);
        if (page->ownPixmap) {
            FreePixmap(page->pixmap);
        }
        if (page->img) {
            // safe across threads: fz_drop_image uses our per-thread cloned
            // ctx for atomic refcount + dealloc via mupdf's locks callbacks.
            fz_drop_image(Ctx(), page->img);
            page->img = nullptr;
        }
        delete page;
    }
}

void EngineImages::EnsurePixmap(ImagePage* page, int pageNo, PixmapDecode decode) {
    if (page->pixmap || page->failedToLoad) {
        return;
    }

    ScopedMutex scope(&page->drawLock);
    if (page->pixmap) {
        return;
    }

    bool ownPixmap = true;
    page->pixmap = LoadPixmapForPage(pageNo, ownPixmap);
    page->ownPixmap = ownPixmap;
    bool allowDecode = page->img && (decode == PixmapDecode::AllowHuge || !FzImageTooBigToFullyDecode(page->img));
    if (!page->pixmap && allowDecode) {
        page->pixmap = FzImageToPixmap(Ctx(), page->img);
        page->ownPixmap = true;
    }
}

// Get content box for image by cropping out margins of similar color
RectF EngineImages::PageContentBox(int pageNo, RenderTarget /*target*/) {
    // try to load bitmap for the image
    auto* page = GetPage(pageNo, true);
    if (!page) return RectF{};
    defer {
        DropPage(page, false);
    };

    EnsurePixmap(page, pageNo, PixmapDecode::AllowHuge);

    auto* pixmap = page->pixmap;
    if (!pixmap || !pixmap->data) return RectF{};

    const int w = pixmap->width, h = pixmap->height;

    // Handle degenerate cases where the image is too small for margin detection
    // Minimum sensible dimension for margin cropping is about 10 pixels
    if (w < 10 || h < 10) {
        return {0, 0, (float)w, (float)h};
    }

    // don't need pixel-perfect margin, so scan 200 points at most
    const int deltaX = std::max(1, w / 200), deltaY = std::max(1, h / 200);

    Rect r(0, 0, w, h);

    auto getPixel = [pixmap](int x, int y) -> uint32_t {
        ReportIf(x < 0 || x >= pixmap->width || y < 0 || y >= pixmap->height);
        return GetPixmapPixelRgbKey(pixmap, x, y);
    };

    uint32_t marginColor;
    // crop the page, but no more than 25% from each side

    // left margin
    marginColor = getPixel(0, h / 2);
    for (; r.x < w / 4 && r.dx > w / 2; r.x += deltaX, r.dx -= deltaX) {
        bool ok = true;
        for (int y = 0; y <= h - deltaY; y += deltaY) {
            ok = getPixel(r.x + deltaX, y) == marginColor;
            if (!ok) break;
        }
        if (!ok) break;
    }

    // right margin
    marginColor = getPixel(w - 1, h / 2);
    for (; r.dx > w / 2; r.dx -= deltaX) {
        bool ok = true;
        for (int y = 0; y <= h - deltaY; y += deltaY) {
            ok = getPixel((r.x + r.dx) - 1 - deltaX, y) == marginColor;
            if (!ok) break;
        }
        if (!ok) break;
    }

    // top margin
    marginColor = getPixel(w / 2, 0);
    for (; r.y < h / 4 && r.dy > h / 2; r.y += deltaY, r.dy -= deltaY) {
        bool ok = true;
        for (int x = r.x; x <= r.x + r.dx - deltaX; x += deltaX) {
            ok = getPixel(x, r.y + deltaY) == marginColor;
            if (!ok) break;
        }
        if (!ok) break;
    }

    // bottom margin
    marginColor = getPixel(w / 2, h - 1);
    for (; r.dy > h / 2; r.dy -= deltaY) {
        bool ok = true;
        for (int x = r.x; x <= r.x + r.dx - deltaX; x += deltaX) {
            ok = getPixel(x, (r.y + r.dy) - 1 - deltaY) == marginColor;
            if (!ok) break;
        }
        if (!ok) break;
    }
    return ToRectF(r);
}

///// ImageEngine handles a single image file /////

class EngineImage : public EngineImages {
  public:
    EngineImage();
    ~EngineImage() override;

    EngineBase* Clone() override;

    TempStr GetPropertyTemp(DocProp prop) override;
    void GetProperties(Props& propsOut) override;

    static EngineBase* CreateFromFile(Str path);
    static EngineBase* CreateFromData(Str data);

    // decoded frames: 1 for normal images, N for multi-page TIFF / animated GIF / ICO.
    // owned by the engine; per-page cache entries may borrow these.
    Vec<Pixmap*> frames;
    FileType imageFormat = FileType::Unknown;

    bool LoadSingleFile(Str path);
    bool LoadFromData(Str data);
    bool FinishLoading(Size fallbackSize = {});

    Pixmap* LoadPixmapForPage(int pageNo, bool& deleteAfterUse) override;
    fz_image* LoadFzImageForPage(fz_context* ctx, int pageNo) override;
    RectF LoadMediabox(int pageNo) override;
    Str GetImageData(int pageNo) override;
    i64 GetImageByteSize(int pageNo) override;
};

EngineImage::EngineImage() {
    kind = kindEngineImage;
}

EngineImage::~EngineImage() {
    for (Pixmap* px : frames) {
        FreePixmap(px);
    }
}

EngineBase* EngineImage::Clone() {
    if ((len(frames) == 0 || !frames[0]) && len(pageInfos) == 0) {
        logf("EngineImage::Clone() failed: no image data for '%s'\n", FilePath() ? FilePath() : StrL("(null)"));
        return nullptr;
    }

    EngineImage* clone = new EngineImage();
    clone->SetFilePath(FilePath());
    clone->defaultExt = str::Dup(defaultExt);
    clone->imageFormat = imageFormat;
    clone->fileDPI = fileDPI;
    clone->sourceData = str::Dup(sourceData);
    for (Pixmap* px : frames) {
        VecAppend(clone->frames, ClonePixmap(px));
    }
    Size fallbackSize;
    if (len(pageInfos) > 0) {
        fallbackSize = PageMediabox(1).Round().Size();
    }
    clone->FinishLoading(fallbackSize);

    return clone;
}

bool EngineImage::LoadSingleFile(Str path) {
    if (len(path) == 0) {
        return false;
    }
    SetFilePath(path);

    Str data = file::ReadFile(path);
    imageFormat = GuessFileTypeFromData(data);
    if (imageFormat == FileType::Unknown) {
        imageFormat = GuessFileTypeFromName(path);
    }
    if (imageFormat == FileType::Unknown) {
        logf("EngineImage::LoadSingleFile: '%s'\n", path);
        ReportIf(imageFormat == FileType::Unknown);
    }

    // TODO: maybe default to file extension and only use detected from content
    // if no extension?
    TempStr fileExt = GfxFileExtFromDataTemp(data);
    if (len(fileExt) == 0) {
        // imageFormat already holds the Kind we resolved above; skip the
        // redundant GuessFileTypeFromName call.
        fileExt = GfxFileExtFromTypeTemp(imageFormat);
    }
    if (len(fileExt) == 0) {
        fileExt = path::GetExtTemp(path);
    }
    if (len(fileExt) == 0) {
        fileExt = StrL("");
    }
    str::ReplaceWithCopy(&defaultExt, fileExt);
    Size fallbackSize = ImageSizeFromDataPortable(data);
    // Huge scans (e.g. 39137x22279 JPEG ≈ 3.5GB BGRA) must not be fully
    // decoded on open. 3.5.2 kept a GDI+ Bitmap and drew it at window size;
    // we keep the encoded bytes and let RenderPage decode at display scale.
    bool isHuge = ImageDecodedPixmapWouldBeHuge(data);
    if (!isHuge && !DecodedByFzDecoder(imageFormat)) {
        frames = PixmapsFromData(data);
    } else if (isHuge) {
        logf("EngineImage::LoadSingleFile: skip eager decode of %dx%d '%s'\n", fallbackSize.dx, fallbackSize.dy, path);
    }
    bool ok = FinishLoading(fallbackSize);
    if (ok) {
        pageInfos[0]->rawData = data;
    } else {
        str::Free(data);
    }
    return ok;
}

bool EngineImage::LoadFromData(Str data) {
    if (len(data) == 0) {
        return false;
    }
    sourceData = str::Dup(data);

    Str fileExt = GfxFileExtFromDataTemp(data);
    if (len(fileExt) == 0) {
        return false;
    }
    str::ReplaceWithCopy(&defaultExt, path::GetExtTemp(fileExt));

    Size fallbackSize = ImageSizeFromDataPortable(data);
    if (!DecodedByFzDecoder(GuessFileTypeFromData(data)) && !ImageDecodedPixmapWouldBeHuge(data)) {
        frames = PixmapsFromData(data);
    }
    bool ok = FinishLoading(fallbackSize);
    if (ok) {
        pageInfos[0]->rawData = str::Dup(data);
    }
    return ok;
}

bool EngineImage::FinishLoading(Size fallbackSize) {
    if ((len(frames) == 0 || !frames[0]) && fallbackSize.IsEmpty()) {
        return false;
    }
    Pixmap* p0 = len(frames) == 0 ? nullptr : frames[0];
    if (p0) {
        fileDPI = p0->xres;
    }

    VecReserve(pageInfos, std::max(1, len(frames)));
    auto* pi = new ImagePageInfo();
    int w = p0 ? p0->width : fallbackSize.dx;
    int h = p0 ? p0->height : fallbackSize.dy;
    pi->mediabox = RectF(0, 0, (float)w, (float)h);
    VecAppend(pageInfos, pi);
    pi->state = PageInfoState::Known;

    // one page per decoded frame (multi-page TIFFs, animated GIFs and ICOs have >1)
    for (int i = 1; i < len(frames); i++) {
        VecAppend(pageInfos, new ImagePageInfo());
    }
    pageCount = len(pageInfos);

    return pageCount > 0;
}

static bool GetExifInt(const ExifParser& parser, ExifProp prop, i64& val) {
    return parser.GetIntProp(prop, &val);
}

static bool GetExifFloat(const ExifParser& parser, ExifProp prop, double& val) {
    return parser.GetFloatProp(prop, &val);
}

static void AddExifStringProp(Props& propsOut, DocProp docProp, const ExifParser& parser, ExifProp prop,
                              ExifProp altProp = ExifProp::None) {
    TempStr val = parser.GetStringProp(prop, altProp);
    if (val) {
        AddProp(propsOut, docProp, val);
    }
}

TempStr EngineImage::GetPropertyTemp(DocProp prop) {
    // loaded from memory (e.g. a PDF file attachment) has no file path
    Str path = FilePath();
    Str data = len(path) > 0 ? file::ReadFile(path) : str::Dup(sourceData);
    if (len(data) == 0) {
        return {};
    }

    ExifParser parser;
    TempStr res;
    if (parser.Parse(data)) {
        if (prop == DocProp::Title) {
            res = parser.GetStringProp(ExifProp::ImageDescription, ExifProp::XPTitle);
        } else if (prop == DocProp::Subject) {
            res = parser.GetStringProp(ExifProp::XPSubject);
        } else if (prop == DocProp::Author) {
            res = parser.GetStringProp(ExifProp::Artist, ExifProp::XPAuthor);
        } else if (prop == DocProp::Copyright) {
            res = parser.GetStringProp(ExifProp::Copyright);
        } else if (prop == DocProp::CreationDate) {
            res = parser.GetStringProp(ExifProp::DateTime, ExifProp::DateTimeDigitized);
        } else if (prop == DocProp::CreatorApp) {
            res = parser.GetStringProp(ExifProp::Software);
        }
    }
    str::Free(data);
    return res;
}

static void AddParsedExifProperties(Str data, const ExifParser& parser, Props& propsOut) {
    TempStr val;
    i64 intVal;
    double fVal;

    Size imgSize = ImageSizeFromDataPortable(data);
    if (!imgSize.IsEmpty()) {
        AddProp(propsOut, DocProp::ImageSize, fmt("%d x %d", imgSize.dx, imgSize.dy));
    } else {
        i64 w = 0, h = 0;
        if ((!GetExifInt(parser, ExifProp::ExifImageWidth, w) && !GetExifInt(parser, ExifProp::ImageWidth, w)) ||
            (!GetExifInt(parser, ExifProp::ExifImageLength, h) && !GetExifInt(parser, ExifProp::ImageLength, h))) {
            w = h = 0;
        }
        if (w > 0 && h > 0) {
            AddProp(propsOut, DocProp::ImageSize, fmt("%d x %d", (int)w, (int)h));
        }
    }

    double dpiX = 0;
    double dpiY = 0;
    if (GetExifFloat(parser, ExifProp::XResolution, dpiX) && GetExifFloat(parser, ExifProp::YResolution, dpiY) &&
        dpiX > 0 && dpiY > 0) {
        if (dpiX == dpiY) {
            AddProp(propsOut, DocProp::Dpi, fmt("%.0f", dpiX));
        } else {
            AddProp(propsOut, DocProp::Dpi, fmt("%.0f x %.0f", dpiX, dpiY));
        }
    }

    AddExifStringProp(propsOut, DocProp::Keywords, parser, ExifProp::XPKeywords);
    AddExifStringProp(propsOut, DocProp::Comment, parser, ExifProp::XPComment);
    AddExifStringProp(propsOut, DocProp::CameraMake, parser, ExifProp::Make);
    AddExifStringProp(propsOut, DocProp::CameraModel, parser, ExifProp::Model);
    AddExifStringProp(propsOut, DocProp::DateOriginal, parser, ExifProp::DateTimeOriginal);

    ExifRational rat;
    if (parser.GetRationalProp(ExifProp::ExposureTime, &rat) && rat.den > 0 && rat.num > 0) {
        if (rat.num == 1) {
            AddProp(propsOut, DocProp::ExposureTime, fmt("1/%u s", (u32)rat.den));
        } else {
            AddProp(propsOut, DocProp::ExposureTime, fmt("%u/%u s", (u32)rat.num, (u32)rat.den));
        }
    }

    if (GetExifFloat(parser, ExifProp::FNumber, fVal) && fVal > 0) {
        AddProp(propsOut, DocProp::FNumber, fmt("f/%.1f", fVal));
    }

    if (GetExifInt(parser, ExifProp::ISOSpeed, intVal)) {
        AddProp(propsOut, DocProp::IsoSpeed, fmt("ISO %u", (u32)intVal));
    }

    if (GetExifFloat(parser, ExifProp::FocalLength, fVal) && fVal > 0) {
        AddProp(propsOut, DocProp::FocalLength, fmt("%.1f mm", fVal));
    }

    if (GetExifInt(parser, ExifProp::FocalLengthIn35mmFilm, intVal)) {
        AddProp(propsOut, DocProp::FocalLength35mm, fmt("%u mm", (u32)intVal));
    }

    if (GetExifInt(parser, ExifProp::Flash, intVal)) {
        AddProp(propsOut, DocProp::Flash, (intVal & 1) ? TrN("Yes") : TrN("No"));
    }

    if (GetExifInt(parser, ExifProp::Orientation, intVal)) {
        AddProp(propsOut, DocProp::Orientation, fmt("%u", (u32)intVal));
    }

    if (GetExifInt(parser, ExifProp::ExposureProgram, intVal)) {
        static const Str exposurePrograms[] = {
            TrN("Not defined"),       TrN("Manual"),           TrN("Normal program"),
            TrN("Aperture priority"), TrN("Shutter priority"), TrN("Creative program"),
            TrN("Action program"),    TrN("Portrait mode"),    TrN("Landscape mode"),
        };
        if (intVal >= 0 && intVal < dimof(exposurePrograms)) {
            AddProp(propsOut, DocProp::ExposureProgram, exposurePrograms[intVal]);
        }
    }

    if (GetExifInt(parser, ExifProp::MeteringMode, intVal)) {
        static const Str meteringModes[] = {TrN("Unknown"), TrN("Average"),    TrN("Center Weighted Average"),
                                            TrN("Spot"),    TrN("Multi Spot"), TrN("Pattern"),
                                            TrN("Partial")};
        if (intVal >= 0 && intVal < dimof(meteringModes)) {
            AddProp(propsOut, DocProp::MeteringMode, meteringModes[intVal]);
        }
    }

    if (GetExifInt(parser, ExifProp::WhiteBalance, intVal)) {
        AddProp(propsOut, DocProp::WhiteBalance, intVal == 0 ? TrN("Auto") : TrN("Manual"));
    }

    if (GetExifFloat(parser, ExifProp::ExposureBiasValue, fVal)) {
        AddProp(propsOut, DocProp::ExposureBias, fmt("%+.1f EV", fVal));
    }

    if (GetExifInt(parser, ExifProp::BitsPerSample, intVal)) {
        AddProp(propsOut, DocProp::BitsPerSample, fmt("%u", (u32)intVal));
    }

    if (GetExifInt(parser, ExifProp::ResolutionUnit, intVal)) {
        Str unitStr = TrN("unknown");
        if (intVal == 2) {
            unitStr = TrN("inches");
        } else if (intVal == 3) {
            unitStr = TrN("centimeters");
        }
        AddProp(propsOut, DocProp::ResolutionUnit, unitStr);
    }

    AddExifStringProp(propsOut, DocProp::Software, parser, ExifProp::Software);
    AddExifStringProp(propsOut, DocProp::DateTime, parser, ExifProp::DateTime);

    if (GetExifInt(parser, ExifProp::YCbCrPositioning, intVal)) {
        AddProp(propsOut, DocProp::YCbCrPositioning, intVal == 1 ? TrN("centered") : TrN("co-sited"));
    }

    AddExifStringProp(propsOut, DocProp::ExifVersion, parser, ExifProp::ExifVersion);
    AddExifStringProp(propsOut, DocProp::DateTimeDigitized, parser, ExifProp::DateTimeDigitized);

    val = parser.GetFormattedPropTemp(ExifProp::ComponentsConfiguration);
    if (val) {
        AddProp(propsOut, DocProp::ComponentsConfig, val);
    }

    if (parser.GetRationalProp(ExifProp::CompressedBitsPerPixel, &rat) && rat.den > 0) {
        double cbpp = (double)rat.num / (double)rat.den;
        if (rat.den == 1) {
            AddProp(propsOut, DocProp::CompressedBpp, fmt("%u", (u32)rat.num));
        } else {
            AddProp(propsOut, DocProp::CompressedBpp, fmt("%.2f", cbpp));
        }
    }

    if (GetExifFloat(parser, ExifProp::MaxApertureValue, fVal)) {
        AddProp(propsOut, DocProp::MaxAperture, fmt("%.2f", fVal));
    }

    if (GetExifInt(parser, ExifProp::LightSource, intVal)) {
        struct LightSourceName {
            i64 value;
            Str name;
        };
        static const LightSourceName names[] = {
            {1, TrN("Daylight")},
            {2, TrN("Fluorescent")},
            {3, TrN("Tungsten")},
            {4, TrN("Flash")},
            {9, TrN("Fine weather")},
            {10, TrN("Cloudy weather")},
            {11, TrN("Shade")},
            {17, TrN("Standard light A")},
            {18, TrN("Standard light B")},
            {19, TrN("Standard light C")},
            {255, TrN("Other")},
        };
        Str lightStr = TrN("Unknown");
        for (const auto& entry : names) {
            if (entry.value == intVal) {
                lightStr = entry.name;
                break;
            }
        }
        AddProp(propsOut, DocProp::LightSource, lightStr);
    }

    AddExifStringProp(propsOut, DocProp::UserComment, parser, ExifProp::UserComment);
    AddExifStringProp(propsOut, DocProp::FlashpixVersion, parser, ExifProp::FlashpixVersion);

    if (GetExifInt(parser, ExifProp::ColorSpace, intVal)) {
        Str csStr = TrN("Unknown");
        if (intVal == 1) {
            csStr = StrL("sRGB");
        } else if (intVal == 0xFFFF) {
            csStr = TrN("Uncalibrated");
        }
        AddProp(propsOut, DocProp::ColorSpace, csStr);
    }

    if (GetExifInt(parser, ExifProp::ExifImageWidth, intVal)) {
        AddProp(propsOut, DocProp::PixelXDimension, fmt("%u", (u32)intVal));
    }
    if (GetExifInt(parser, ExifProp::ExifImageLength, intVal)) {
        AddProp(propsOut, DocProp::PixelYDimension, fmt("%u", (u32)intVal));
    }

    if (GetExifInt(parser, ExifProp::FileSource, intVal) && intVal == 3) {
        AddProp(propsOut, DocProp::FileSource, StrL("DSC"));
    }

    if (GetExifInt(parser, ExifProp::SceneType, intVal) && intVal == 1) {
        AddProp(propsOut, DocProp::SceneType, TrN("A directly photographed image"));
    }
}

static void AddDpiIfMissing(Props& propsOut, float dpiX, float dpiY) {
    if (dpiX < 1 || dpiY < 1) {
        return;
    }
    if (GetPropIdx(propsOut, DocProp::Dpi) >= 0) {
        return;
    }
    if (fabsf(dpiX - dpiY) < 0.5f) {
        AddProp(propsOut, DocProp::Dpi, fmt("%.0f", dpiX));
    } else {
        AddProp(propsOut, DocProp::Dpi, fmt("%.0f x %.0f", dpiX, dpiY));
    }
}

// PNG pHYs (pixels/meter) and JPEG JFIF density. Used when there is no EXIF
// resolution — most PNGs have none, but they still have a size and often pHYs.
static bool ImageDpiFromData(Str data, float& dpiX, float& dpiY) {
    dpiX = dpiY = 0;
    if (len(data) < 16) {
        return false;
    }
    const u8* d = (const u8*)data.s;
    int n = data.len;

    static const u8 kPngSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (n >= 8 && MemEq(d, kPngSig, 8)) {
        int idx = 8;
        while (idx + 12 <= n) {
            u32 chunkLen = UInt32BE(d + idx);
            const u8* type = d + idx + 4;
            if (MemEq(type, "pHYs", 4) && chunkLen >= 9 && idx + 17 <= n) {
                const u8* p = d + idx + 8;
                u32 x = UInt32BE(p);
                u32 y = UInt32BE(p + 4);
                // unit 1 = meter; 0 is only an aspect ratio
                if (p[8] == 1 && x > 0 && y > 0) {
                    dpiX = (float)x * 0.0254f;
                    dpiY = (float)y * 0.0254f;
                    return true;
                }
                return false;
            }
            if (MemEq(type, "IEND", 4)) {
                break;
            }
            if (chunkLen > (u32)(n - idx)) {
                break;
            }
            idx += 12 + (int)chunkLen;
        }
        return false;
    }

    if (d[0] == 0xFF && d[1] == 0xD8) {
        int i = 2;
        while (i + 4 <= n) {
            if (d[i] != 0xFF) {
                break;
            }
            while (i < n && d[i] == 0xFF) {
                i++;
            }
            if (i >= n) {
                break;
            }
            u8 marker = d[i++];
            if (marker == 0xD8 || marker == 0xD9 || (marker >= 0xD0 && marker <= 0xD7)) {
                continue;
            }
            if (i + 2 > n) {
                break;
            }
            int seglen = (d[i] << 8) | d[i + 1];
            if (seglen < 2 || i + seglen > n) {
                break;
            }
            if (marker == 0xE0 && seglen >= 16 && MemEq(d + i + 2, "JFIF", 4)) {
                u8 units = d[i + 9];
                u32 x = (u32)((d[i + 10] << 8) | d[i + 11]);
                u32 y = (u32)((d[i + 12] << 8) | d[i + 13]);
                if (x > 0 && y > 0) {
                    if (units == 1) {
                        dpiX = (float)x;
                        dpiY = (float)y;
                        return true;
                    }
                    if (units == 2) {
                        dpiX = (float)x * 2.54f;
                        dpiY = (float)y * 2.54f;
                        return true;
                    }
                }
                return false;
            }
            if (marker == 0xDA) {
                break;
            }
            i += seglen;
        }
    }
    return false;
}

static void GetExifPropertiesFromData(Str data, Props& propsOut) {
    if (len(data) == 0) {
        return;
    }
    AddProp(propsOut, DocProp::ImageFileSize, fmt("%d", (int)data.len));

    // Size lives in the image header (IHDR / SOF / …), not in EXIF. Gating
    // it on ExifParser left PNG and other EXIF-less files with no size.
    Size imgSize = ImageSizeFromDataPortable(data);
    if (!imgSize.IsEmpty()) {
        AddProp(propsOut, DocProp::ImageSize, fmt("%d x %d", imgSize.dx, imgSize.dy));
    }

    ExifParser parser;
    if (parser.Parse(data)) {
        AddParsedExifProperties(data, parser, propsOut);
    }

    float dpiX = 0, dpiY = 0;
    if (ImageDpiFromData(data, dpiX, dpiY)) {
        AddDpiIfMissing(propsOut, dpiX, dpiY);
    }
}

void EngineImage::GetProperties(Props& propsOut) {
    EngineBase::GetProperties(propsOut);
}

void EngineImages::GetImageProperties(int pageNo, Props& propsOut) {
    TempStr imgPath = GetImagePathTemp(pageNo);
    if (imgPath) {
        AddProp(propsOut, DocProp::ImagePath, imgPath);
    }
    Str data = GetImageData(pageNo);
    GetExifPropertiesFromData(data, propsOut);
    if (GetPropIdx(propsOut, DocProp::ImageSize) < 0) {
        RectF box = PageMediabox(pageNo);
        if (box.dx > 0 && box.dy > 0) {
            AddProp(propsOut, DocProp::ImageSize, fmt("%d x %d", (int)box.dx, (int)box.dy));
        }
    }
    // Already-decoded frames (EngineImage) have WIC/GDI+ resolution, which is
    // what we used to show even when the file has no EXIF / pHYs.
    if (GetPropIdx(propsOut, DocProp::Dpi) < 0 && kind == kindEngineImage) {
        auto* img = (EngineImage*)this;
        int idx = pageNo - 1;
        if (idx >= 0 && idx < len(img->frames) && img->frames[idx]) {
            AddDpiIfMissing(propsOut, img->frames[idx]->xres, img->frames[idx]->yres);
        }
    }
}

Pixmap* EngineImage::LoadPixmapForPage(int pageNo, bool& deleteAfterUse) {
    int idx = pageNo - 1;
    if (idx < 0 || idx >= len(frames)) {
        Str data = GetImageData(pageNo);
        deleteAfterUse = true;
        return PixmapFromData(data);
    }
    deleteAfterUse = false;
    return frames[idx];
}

Str EngineImage::GetImageData(int /*pageNo*/) {
    ScopedRecursiveMutex scope(&cacheLock);
    auto* pi = pageInfos[0];
    if (len(pi->rawData) == 0) {
        Str path = FilePath();
        pi->rawData = path ? file::ReadFile(path) : str::Dup(sourceData);
    }
    return pi->rawData;
}

i64 EngineImage::GetImageByteSize(int /*pageNo*/) {
    Str path = FilePath();
    if (path) {
        i64 n = file::GetSize(path);
        if (n >= 0) {
            return n;
        }
    }
    if (len(sourceData) > 0) {
        return sourceData.len;
    }
    if (len(pageInfos) > 0 && len(pageInfos[0]->rawData) > 0) {
        return pageInfos[0]->rawData.len;
    }
    return -1;
}

fz_image* EngineImage::LoadFzImageForPage(fz_context* ctx, int pageNo) {
    // mupdf's GIF loader composites every frame onto one pixmap (the last).
    // Multi-frame TIFF/GIF/ICO pages come from `frames` via LoadPixmapForPage.
    if (len(frames) > 1 || pageNo != 1) {
        return nullptr;
    }
    return EngineImages::LoadFzImageForPage(ctx, pageNo);
}

RectF EngineImage::LoadMediabox(int pageNo) {
    int idx = pageNo - 1;
    if (idx >= 0 && idx < len(frames) && frames[idx]) {
        return {0, 0, (float)frames[idx]->width, (float)frames[idx]->height};
    }
    return {};
}

static EngineBase* CreateImageEngine(Str source, bool (EngineImage::*load)(Str)) {
    EngineImage* engine = new EngineImage();
    bool ok = (engine->*load)(source);
    // decoding might run a 3rd-party WIC codec (e.g. CopyTrans HEIC) that
    // unmasks fp exceptions on this thread, which would crash later float math
#if OS_WIN
    MaskFpExceptions();
#endif
    if (!ok) {
        SafeEngineRelease(&engine);
        return nullptr;
    }
    return engine;
}

EngineBase* EngineImage::CreateFromFile(Str path) {
    logf("EngineImage::CreateFromFile(%s)\n", path);
    return CreateImageEngine(path, &EngineImage::LoadSingleFile);
}

EngineBase* EngineImage::CreateFromData(Str data) {
    return CreateImageEngine(data, &EngineImage::LoadFromData);
}

// clang-format off
static FileType imageEngineTypes[] = {
    FileType::Png,  FileType::Jpeg, FileType::Gif,
    FileType::Tiff, FileType::Bmp,  FileType::Tga,
    FileType::Jxr,  FileType::Hdp,  FileType::Wdp,
    FileType::Webp, FileType::Jp2,  FileType::Heic,
    FileType::Avif, FileType::Jxl,  FileType::Ico
};
// clang-format on

bool IsEngineImageSupportedFileType(FileType kind) {
    int n = dimofi(imageEngineTypes);
    return FileTypeIndexOf(imageEngineTypes, n, kind) >= 0;
}

EngineBase* CreateEngineImageFromFile(Str path) {
    logf("CreateEngineImageFromFile(%s)\n", path);
    return EngineImage::CreateFromFile(path);
}

EngineBase* CreateEngineImageFromData(Str data) {
    log(StrL("CreateEngineImageFromData\n"));
    return EngineImage::CreateFromData(data);
}

///// ImageDirEngine handles a directory full of image files /////

class EngineImageDir : public EngineImages {
  public:
    EngineImageDir() {
        fileDPI = 96.0f;
        kind = kindEngineImageDir;
        str::ReplaceWithCopy(&defaultExt, StrL(""));
        // TODO: is there a better place to expose pageFileNames
        // than through page labels?
        hasPageLabels = true;
    }

    ~EngineImageDir() override { DestroyTocTree(tocTree); }

    EngineBase* Clone() override {
        Str path = FilePath();
        if (path) {
            return CreateFromFile(path);
        }
        return nullptr;
    }

    Str GetFileData() override { return {}; }
    bool SaveFileAs(Str dstPath) override;

    TempStr GetPropertyTemp(DocProp /*prop*/) override { return {}; }

    TempStr GetPageLabelTemp(int pageNo) const override;
    int GetPageByLabel(Str label) const override;

    TocTree* GetToc() override;

    static EngineBase* CreateFromFile(Str path);

    // protected:

    Pixmap* LoadPixmapForPage(int pageNo, bool& deleteAfterUse) override;
    RectF LoadMediabox(int pageNo) override;
    Str GetImageData(int pageNo) override;
    TempStr GetImagePathTemp(int pageNo) override { return str::DupTemp(pageFileNames[pageNo - 1]); }

    StrVec pageFileNames;
    TocTree* tocTree = nullptr;
};

static bool LoadImageDir(EngineImageDir* e, Str dir) {
    e->SetFilePath(dir);

    DirIter di{dir};
    bool notDir = true;
    for (DirIterEntry* de : di) {
        if (de->isDir) {
            continue;
        }
        auto path = de->filePath;
        FileType kind = GuessFileTypeFromName(path, notDir);
        if (IsEngineImageSupportedFileType(kind)) {
            e->pageFileNames.Append(path);
        }
    }

    int nFiles = len(e->pageFileNames);
    if (nFiles == 0) {
        return false;
    }

    SortNatural(&e->pageFileNames);

    VecReserve(e->pageInfos, nFiles);
    for (int i = 0; i < nFiles; i++) {
        ImagePageInfo* pi = new ImagePageInfo();
        VecAppend(e->pageInfos, pi);
    }

    e->pageCount = nFiles;

    // TODO: better handle the case where images have different resolutions
    ImagePage* page = e->GetPage(1);
    if (page) {
        if (page->pixmap) {
            e->fileDPI = page->pixmap->xres;
        }
        e->DropPage(page, false);
    }
    return true;
}

TempStr EngineImageDir::GetPageLabelTemp(int pageNo) const {
    if (pageNo < 1 || pageCount < pageNo) {
        return EngineBase::GetPageLabelTemp(pageNo);
    }

    Str path = pageFileNames[pageNo - 1];
    TempStr fileName = path::GetBaseNameTemp(path);
    TempStr ext = path::GetExtTemp(fileName);
    if (len(ext) == 0) {
        return str::DupTemp(fileName);
    }
    int n = str::IndexOf(fileName, ext);
    if (n < 0) {
        n = fileName.len;
    }
    return str::DupTemp(Str(fileName.s, n));
}

int EngineImageDir::GetPageByLabel(Str label) const {
    for (int i = 0; i < len(pageFileNames); i++) {
        Str pagePath = pageFileNames[i];
        TempStr fileName = path::GetBaseNameTemp(pagePath);
        TempStr ext = path::GetExtTemp(fileName);
        Str maybeExt = fileName;
        if (!str::TrimPrefix(maybeExt, label)) {
            continue;
        }
        if (str::Eq(maybeExt, ext) || len(maybeExt) == 0) {
            return i + 1;
        }
    }

    return EngineBase::GetPageByLabel(label);
}

static TocItem* newImageDirTocItem(Arena* arena, TocItem* parent, Str title, int pageNo) {
    auto* res = AllocTocItem(arena, title, pageNo);
    res->parent = parent;
    return res;
};

TocTree* EngineImageDir::GetToc() {
    if (tocTree) {
        return tocTree;
    }
    TempStr label = GetPageLabelTemp(1);
    TocItem* root = newImageDirTocItem(arena, nullptr, label, 1);
    root->id = 1;
    TocItem* tail = root;
    for (int i = 2; i <= PageCount(); i++) {
        label = GetPageLabelTemp(i);
        TocItem* item = newImageDirTocItem(arena, nullptr, label, i);
        item->id = i;
        tail->next = item;
        tail = item;
    }
    auto* realRoot = AllocTocItem(arena, {}, 0);
    realRoot->child = root;
    tocTree = AllocTocTree(arena, realRoot);
    return tocTree;
}

bool EngineImageDir::SaveFileAs(Str dstPath) {
    // only copy the files if the target directory doesn't exist yet
    bool ok = dir::CreateAll(dstPath);
    if (!ok) {
        return false;
    }
    for (Str pathOld : pageFileNames) {
        TempStr fileName = path::GetBaseNameTemp(pathOld);
        TempStr pathNew = path::JoinTemp(dstPath, fileName);
        ok = ok && file::Copy(pathNew, pathOld, true);
    }
    return ok;
}

Pixmap* EngineImageDir::LoadPixmapForPage(int pageNo, bool& deleteAfterUse) {
    if (ReportIf(pageNo < 1 || pageNo > len(pageFileNames))) {
        return nullptr;
    }
    Str path = pageFileNames[pageNo - 1];
    Str bmpData = file::ReadFile(path);
    if (len(bmpData) == 0) {
        return nullptr;
    }
    deleteAfterUse = true;
    Pixmap* res = PixmapFromData(bmpData);
    str::Free(bmpData);
    return res;
}

Str EngineImageDir::GetImageData(int pageNo) {
    if (ReportIf(pageNo < 1 || pageNo > len(pageInfos) || pageNo > len(pageFileNames))) {
        return {};
    }
    ScopedRecursiveMutex scope(&cacheLock);
    auto* pi = pageInfos[pageNo - 1];
    if (len(pi->rawData) == 0) {
        Str path = pageFileNames[pageNo - 1];
        pi->rawData = file::ReadFile(path);
    }
    return pi->rawData;
}

RectF EngineImageDir::LoadMediabox(int pageNo) {
    Str path = pageFileNames[pageNo - 1];

    // the size lives in the header, so read just the front of the file: images
    // in a dir are often multi-MB scans and this runs for every page on open.
    // The header buffer is scratch: give it back to the temp arena on the way
    // out so opening a big dir doesn't grow the arena by 64 KB per page.
    AutoArenaSavepoint scratch;
    u8* buf = AllocArrayTemp<u8>(kImageSizeFromDataPartialSize);
    if (buf) {
        int nRead = file::ReadN(path, buf, (size_t)kImageSizeFromDataPartialSize);
        if (nRead > 0) {
            Size size = ImageSizeFromDataPortable(Str((char*)buf, nRead), true);
            if (!size.IsEmpty()) {
                return {0, 0, (float)size.dx, (float)size.dy};
            }
        }
    }

    // header didn't have it (or the file is odd): fall back to the full image
    Str bmpData = file::ReadFile(path);
    if (bmpData) {
        Size size = ImageSizeFromDataPortable(bmpData);
        str::Free(bmpData);
        return {0, 0, (float)size.dx, (float)size.dy};
    }
    return {};
}

EngineBase* EngineImageDir::CreateFromFile(Str path) {
    ReportIf(!dir::Exists(path));
    EngineImageDir* engine = new EngineImageDir();
    if (!LoadImageDir(engine, path)) {
        SafeEngineRelease(&engine);
        return nullptr;
    }
    return engine;
}

bool IsEngineImageDirSupportedFile(Str fileName, bool /*sniff*/) {
    // whether it actually contains images will be checked in LoadImageDir
    return dir::Exists(fileName);
}

EngineBase* CreateEngineImageDirFromFile(Str fileName) {
    return EngineImageDir::CreateFromFile(fileName);
}

///// CbxEngine handles comic book files (either .cbz, .cbr, .cb7 or .cbt) /////

struct ComicInfoParser {
    Str propTitle;
    StrVec propAuthors;
    Str propSummary;
    int year = 0;
    int month = 0;

    // ComicInfo.xml <Page Image="N" Bookmark="..."/> entries (Image is 0-based)
    Vec<int> bookmarkImageIdx;
    StrVec bookmarkTitles;

    ~ComicInfoParser() {
        str::Free(propTitle);
        str::Free(propSummary);
    }

    void Parse(Str xmlData);
    void AddAuthor(Str author);
    void AddBookmark(int imageIdx, Str title);
};

void ComicInfoParser::AddAuthor(Str author) {
    if (len(author) > 0 && !propAuthors.Contains(author)) {
        propAuthors.Append(author);
    }
}

void ComicInfoParser::AddBookmark(int imageIdx, Str title) {
    if (len(title) == 0 || imageIdx < 0) {
        return;
    }
    VecAppend(bookmarkImageIdx, imageIdx);
    bookmarkTitles.Append(title);
}

static void ComicInfoVisitNode(ComicInfoParser* cip, const GumboNode* root) {
    // iterative pre-order DFS so a deeply nested document can't overflow the stack
    Vec<const GumboNode*> toVisit;
    VecAppend(toVisit, root);
    while (len(toVisit) > 0) {
        const GumboNode* node = VecPop(toVisit);
        if (!node) {
            continue;
        }
        if (node->type == GUMBO_NODE_ELEMENT) {
            if (GumboTagNameIs(node, StrL("Title"))) {
                TempStr v = GumboTextContentTemp(node);
                if (v) {
                    str::ReplaceWithCopy(&cip->propTitle, v);
                }
            } else if (GumboTagNameIs(node, StrL("Year"))) {
                TempStr v = GumboTextContentTemp(node);
                if (v) {
                    cip->year = ParseInt(v);
                }
            } else if (GumboTagNameIs(node, StrL("Month"))) {
                TempStr v = GumboTextContentTemp(node);
                if (v) {
                    cip->month = ParseInt(v);
                }
            } else if (GumboTagNameIs(node, StrL("Summary"))) {
                TempStr v = GumboTextContentTemp(node, GumboTextMode::DescendantsWithBreaks);
                if (v) {
                    str::ReplaceWithCopy(&cip->propSummary, v);
                }
            } else if (GumboTagNameIs(node, StrL("Writer"))) {
                cip->AddAuthor(GumboTextContentTemp(node));
            } else if (GumboTagNameIs(node, StrL("Penciller"))) {
                cip->AddAuthor(GumboTextContentTemp(node));
            } else if (GumboTagNameIs(node, StrL("Page"))) {
                const GumboAttribute* imageAttr = gumbo_get_attribute(&node->v.element.attributes, "Image");
                const GumboAttribute* bookmarkAttr = gumbo_get_attribute(&node->v.element.attributes, "Bookmark");
                if (imageAttr && bookmarkAttr) {
                    cip->AddBookmark(ParseInt(Str(imageAttr->value)), Str(bookmarkAttr->value));
                }
            }
        }
        GumboPushChildren(toVisit, node);
    }
}

// extract ComicInfo.xml metadata
// cf. http://comicrack.cyolito.com/downloads/comicrack/ComicRack/Support-Files/ComicInfoSchema.zip/
void ComicInfoParser::Parse(Str xmlData) {
    if (len(xmlData) == 0) {
        return;
    }
    // Detect the encoding from a leading BOM and produce UTF-8 (gumbo expects
    // UTF-8 input). Handles UTF-8, UTF-16 LE, and UTF-16 BE BOMs; if there's
    // no BOM the data is treated as UTF-8 (ComicInfo.xml's spec encoding).
    TempStr utf8 = strconv::UnknownToUtf8Temp(xmlData);
    if (len(utf8) == 0) {
        return;
    }
    // In HTML mode a self-closing <Title/> swallows the remaining metadata and bookmarks.
    GumboDoc doc(utf8, GumboMode::XmlFragment);
    ComicInfoVisitNode(this, doc.Document());
}

class EngineCbx : public EngineImages {
  public:
    explicit EngineCbx(Archive* arch);
    ~EngineCbx() override;

    EngineBase* Clone() override;

    TempStr GetPropertyTemp(DocProp prop) override;
    void GetProperties(Props& propsOut) override;

    TocTree* GetToc() override;

    // realPath: when non-null we actually open the archive from this
    // (local) path but still report `path` via FilePath() so callers
    // (file history, bookmarks, etc.) see the user's original file.
    static EngineBase* CreateFromFile(Str path, Str password = {}, Archive::Format* formatOut = nullptr,
                                      bool* isEncryptedOut = nullptr, FileType hintType = FileType::Unknown,
                                      Str realPath = {});
    static EngineBase* CreateFromData(Str data);

    // tocTree comes from ComicInfo.xml, not synthesized from file / folder names
    bool tocFromComicInfo = false;

  protected:
    fz_image* LoadFzImageForPage(fz_context* ctx, int pageNo) override;
    Pixmap* LoadPixmapForPage(int pageNo, bool& deleteAfterUse) override;
    RectF LoadMediabox(int pageNo) override;
    Str GetImageData(int pageNo) override;
    TempStr GetImagePathTemp(int pageNo) override { return str::DupTemp(files[pageNo - 1]->name); }
    i64 GetImageByteSize(int pageNo) override;

    bool LoadFromFile(Str fileName);
    Str GetSourceData() const override { return cbxArchive ? cbxArchive->GetCompressedData() : Str{}; }
    bool FinishLoading();
    void PrefetchPageAfter(int pageNo);

    // access to cbxFile must be protected after initialization (with cacheLock)
    Archive* cbxArchive = nullptr;
    Vec<Archive::FileInfo*> files;
    // the page a prefetch was last started for
    AtomicInt prefetchedPageNo = 0;
    TocTree* tocTree = nullptr;

    // When set, the archive was actually opened from this local path (e.g.
    // a cached copy of a network-drive file). FilePath() still returns the
    // original path so file history / bookmarks / state track the user's
    // real file, not our cache.
    Str physicalPath;

    ComicInfoParser cip;
};

// TODO: refactor so that doesn't have to keep <arch>
EngineCbx::EngineCbx(Archive* archive) {
    cbxArchive = archive;
    kind = kindEngineComicBooks;
    isPasswordProtected = archive->isEncrypted;
}

EngineCbx::~EngineCbx() {
    DestroyTocTree(tocTree);
    delete cbxArchive;
    str::Free(physicalPath);
}

EngineBase* EngineCbx::Clone() {
    EngineBase* clone = nullptr;
    Str path = FilePath();
    Str data = GetSourceData();
    if (data) {
        clone = CreateFromData(data);
        if (!clone) {
            log(StrL("EngineCbx::Clone() failed: CreateFromData() failed\n"));
        }
    } else if (path) {
        // keep the cached-local-copy in play on the clone too
        clone = CreateFromFile(path, {}, nullptr, nullptr, FileType::Unknown, physicalPath);
        if (!clone) {
            logf("EngineCbx::Clone() failed: CreateFromFile('%s') failed\n", path);
        }
    } else {
        logf("EngineCbx::Clone() failed: no stream or file path\n");
    }
    if (clone && data) {
        // A file reopened by path can contain different pages even when the
        // page count matches. Only reuse boxes from the same in-memory data.
        ((EngineImages*)clone)->CopyMediaboxesFrom(this);
    }
    return clone;
}

bool EngineCbx::LoadFromFile(Str file) {
    if (len(file) == 0) {
        return false;
    }
    SetFilePath(file);
    return FinishLoading();
}

static bool cmpArchFileInfoByName(Archive::FileInfo* f1, Archive::FileInfo* f2) {
    return str::CmpNatural(f1->name, f2->name) < 0;
}

static Str GetExtFromArchiveType(Archive* cbxFile) {
    switch (cbxFile->format) {
        case Archive::Format::Zip:
            return StrL(".cbz");
        case Archive::Format::Rar:
            return StrL(".cbr");
        case Archive::Format::SevenZip:
            return StrL(".cb7");
        case Archive::Format::Tar:
            return StrL(".cbt");
        case Archive::Format::Directory:
        case Archive::Format::Unknown:
            break;
    }
    ReportIf(true);
    return {};
}

constexpr int kMaxArchivePathParts = 32;

// Split an archive member path on / or \. Skips empty, ".", and ".." parts.
static int SplitArchivePath(Str path, Str* parts, int maxParts) {
    int n = 0;
    int i = 0;
    while (i < path.len && n < maxParts) {
        while (i < path.len && path::IsSep(path.s[i])) {
            i++;
        }
        int start = i;
        while (i < path.len && !path::IsSep(path.s[i])) {
            i++;
        }
        if (i == start) {
            break;
        }
        Str part(path.s + start, i - start);
        if (str::Eq(part, StrL(".")) || str::Eq(part, StrL(".."))) {
            continue;
        }
        parts[n++] = part;
    }
    return n;
}

struct CbxTocFolder {
    TocItem* item;
    TocItem** nextChild;
    Str name;
};

static void TocAppendChild(CbxTocFolder& parent, TocItem* child) {
    child->parent = parent.item;
    *parent.nextChild = child;
    parent.nextChild = &child->next;
}

// Folder-aware ToC from archive member paths (issue #5317). A directory
// shared by every file (e.g. all images in "images/") is stripped so a
// single-folder comic stays a flat list. Remaining chapter folders become
// tree nodes; clicking a folder goes to its first page.
static TocItem* BuildCbxFolderToc(Arena* arena, const Vec<Archive::FileInfo*>& files) {
    int nFiles = len(files);
    if (nFiles <= 0) {
        return nullptr;
    }

    Str firstParts[kMaxArchivePathParts];
    int firstN = SplitArchivePath(files[0]->name, firstParts, kMaxArchivePathParts);
    int common = firstN > 0 ? firstN - 1 : 0;
    bool anyFolder = false;
    for (int i = 0; i < nFiles; i++) {
        Str parts[kMaxArchivePathParts];
        int n = SplitArchivePath(files[i]->name, parts, kMaxArchivePathParts);
        int nDir = n > 0 ? n - 1 : 0;
        int m = common < nDir ? common : nDir;
        for (int k = 0; k < m; k++) {
            if (!str::Eq(firstParts[k], parts[k])) {
                m = k;
                break;
            }
        }
        common = m;
        if (nDir > common) {
            anyFolder = true;
        }
    }
    if (!anyFolder) {
        return nullptr;
    }

    auto* realRoot = AllocTocItem(arena, {}, 0);
    CbxTocFolder stack[kMaxArchivePathParts];
    stack[0] = {realRoot, &realRoot->child, {}};
    int depth = 0;
    int idCounter = 0;

    for (int i = 0; i < nFiles; i++) {
        Str parts[kMaxArchivePathParts];
        int n = SplitArchivePath(files[i]->name, parts, kMaxArchivePathParts);
        if (n <= common) {
            continue;
        }
        int nDir = n - 1;
        int match = 0;
        while (match < depth && common + match < nDir && str::Eq(stack[match + 1].name, parts[common + match])) {
            match++;
        }
        depth = match;

        for (int k = common + match; k < nDir; k++) {
            TocItem* folder = AllocTocItem(arena, parts[k], i + 1);
            folder->isOpenDefault = true;
            folder->id = ++idCounter;
            TocAppendChild(stack[depth], folder);
            stack[++depth] = {folder, &folder->child, parts[k]};
        }

        TocItem* leaf = AllocTocItem(arena, parts[n - 1], i + 1);
        leaf->id = ++idCounter;
        TocAppendChild(stack[depth], leaf);
    }

    if (!realRoot->child) {
        FreeTocItemRec(arena, realRoot);
        return nullptr;
    }
    return realRoot;
}

bool EngineCbx::FinishLoading() {
    ReportIf(!cbxArchive);
    if (!cbxArchive) {
        return false;
    }

    auto timeStart = TimeGet();
    defer {
        auto dur = TimeSinceInMs(timeStart);
        logf("EngineCbx::FinisHLoading() in %.2f ms\n", dur);
    };

    // not using the resolution of the contained images seems to be
    // expected, cf.
    // https://web.archive.org/web/20140201010902/http://forums.fofou.org:80/sumatrapdf/topic?id=3183827&comments=5
    // TODO: return DpiGetForHwnd(HWND_DESKTOP) instead?
    fileDPI = 96.f;

    Str ext = GetExtFromArchiveType(cbxArchive);
    str::ReplaceWithCopy(&defaultExt, ext);

    Vec<Archive::FileInfo*> pageFiles;

    const auto& fileInfos = cbxArchive->GetFileInfos();
    int n = len(fileInfos);
    for (int i = 0; i < n; i++) {
        auto* fileInfo = fileInfos[i];
        Str fileName = fileInfo->name;
        if (len(fileName) == 0) {
            continue;
        }
        if (Archive::Format::Zip == cbxArchive->format && str::StartsWithI(fileName, StrL("_rels/.rels"))) {
            // bail, if we accidentally try to load an XPS file
            return false;
        }

        // an archive member name, not a path on disk: nothing to probe
        FileType kind = GuessFileTypeFromName(fileName, true);
        bool isPage = IsEngineImageSupportedFileType(kind) || FileType::Svg == kind;
        if (isPage &&
            // OS X occasionally leaves metadata with image extensions
            !str::StartsWith(path::GetBaseNameTemp(fileName), StrL("."))) {
            VecAppend(pageFiles, fileInfo);
        }
    }

    constexpr int kMaxComicInfoSize = 4 * 1024 * 1024;
    Archive::FileInfo* metadataFi = nullptr;
    int metadataId = cbxArchive->GetFileId(StrL("ComicInfo.xml"));
    if (metadataId >= 0) {
        auto* fi = fileInfos[metadataId];
        if (fi->fileSizeUncompressed >= 0 && fi->fileSizeUncompressed <= kMaxComicInfoSize) {
            metadataFi = cbxArchive->GetFileDataById(metadataId);
        }
    }
    if (metadataFi && metadataFi->data) {
        Str metadata = Str(metadataFi->data, metadataFi->fileSizeUncompressed);
        cip.Parse(metadata);
    }
    int nFiles = len(pageFiles);
    if (nFiles == 0) {
        delete cbxArchive;
        cbxArchive = nullptr;
        return false;
    }

    // encrypted archives list entries but can't extract data without password
    if (cbxArchive->isEncrypted && len(cbxArchive->password) == 0) {
        delete cbxArchive;
        cbxArchive = nullptr;
        return false;
    }

    // verify password by trying to extract the smallest file
    if (cbxArchive->isEncrypted && cbxArchive->password) {
        Archive::FileInfo* smallest = pageFiles[0];
        for (int i = 1; i < nFiles; i++) {
            if (pageFiles[i]->fileSizeUncompressed < smallest->fileSizeUncompressed) {
                smallest = pageFiles[i];
            }
        }
        auto* fi = cbxArchive->GetFileDataById(smallest->fileId);
        if (!fi || !fi->data) {
            logf("EngineCbx::FinishLoading(): wrong password, failed to extract file\n");
            delete cbxArchive;
            cbxArchive = nullptr;
            return false;
        }
    }

    std::sort(pageFiles.begin(), pageFiles.end(), cmpArchFileInfoByName);

    VecReserve(pageInfos, nFiles);
    for (int i = 0; i < nFiles; i++) {
        auto* pi = new ImagePageInfo();
        VecAppend(pageInfos, pi);
    }
    files = pageFiles;
    pageCount = nFiles;

    TocItem* tocBuildRoot = nullptr;
    TocItem* tocBuildCurr = nullptr;
    auto addTocItem = [&](Str title, int pageNo) {
        TocItem* ti = AllocTocItem(arena, title, pageNo);
        if (!tocBuildRoot) {
            tocBuildRoot = ti;
        } else if (tocBuildCurr) {
            tocBuildCurr->next = ti;
        }
        tocBuildCurr = ti;
    };

    int nBookmarks = len(cip.bookmarkImageIdx);
    if (nBookmarks > 0) {
        Vec<int> order;
        for (int i = 0; i < nBookmarks; i++) {
            VecAppend(order, i);
        }
        std::sort(order.begin(), order.end(),
                  [&](int a, int b) { return cip.bookmarkImageIdx[a] < cip.bookmarkImageIdx[b]; });
        for (int oi = 0; oi < nBookmarks; oi++) {
            int bi = order[oi];
            int pageNo = cip.bookmarkImageIdx[bi] + 1;
            if (pageNo < 1 || pageNo > pageCount) {
                continue;
            }
            addTocItem(cip.bookmarkTitles[bi], pageNo);
        }
        if (tocBuildRoot) {
            auto* realRoot = AllocTocItem(arena, {}, 0);
            realRoot->child = tocBuildRoot;
            tocTree = AllocTocTree(arena, realRoot);
            tocFromComicInfo = true;
        }
    } else {
        TocItem* folderRoot = BuildCbxFolderToc(arena, files);
        if (folderRoot) {
            tocTree = AllocTocTree(arena, folderRoot);
        } else {
            for (int i = 0; i < pageCount; i++) {
                Str fname = files[i]->name;
                TempStr baseName = path::GetBaseNameTemp(fname);
                addTocItem(baseName, i + 1);
            }
            if (tocBuildRoot) {
                auto* realRoot = AllocTocItem(arena, {}, 0);
                realRoot->child = tocBuildRoot;
                tocTree = AllocTocTree(arena, realRoot);
            }
        }
    }

    return true;
}

TocTree* EngineCbx::GetToc() {
    return tocTree;
}

struct CbxPrefetch {
    EngineCbx* engine;
    Archive* archive;
    int fileId;
};

// prefetch threads still running; each holds a reference to its engine
static AtomicInt gCbxPrefetchesRunning = 0;

static void CbxPrefetchThread(CbxPrefetch* p) {
    p->archive->GetFileDataById(p->fileId);
    p->engine->Release();
    delete p;
    AtomicIntDec(&gCbxPrefetchesRunning);
    AtomicIntDec(&gDangerousThreadCount);
}

// A prefetch can drop an engine's last reference. Exiting under it destroys
// statics the engine's destructor still uses, so `cli` waits before it exits.
void WaitForCbxPrefetches() {
    while (AtomicIntGet(&gCbxPrefetchesRunning) > 0) {
        SleepInMs(1);
    }
}

// Paging forward asks for page N's media box and data while N+1 is still
// unread; extracting N+1 now, off the UI thread, makes that next query a
// cache hit. One prefetch per page, whichever thread asked first.
void EngineCbx::PrefetchPageAfter(int pageNo) {
    int next = pageNo + 1;
    if (next > len(files) || AtomicIntGet(&prefetchedPageNo) == next) {
        return;
    }
    Archive::FileInfo* fi = files[next - 1];
    if (fi->data || fi->failed) {
        return;
    }
    AtomicIntSet(&prefetchedPageNo, next);
    AddRef();
    AtomicIntInc(&gCbxPrefetchesRunning);
    AtomicIntInc(&gDangerousThreadCount);
    auto* p = new CbxPrefetch{this, cbxArchive, fi->fileId};
    RunAsync(MkFunc0(CbxPrefetchThread, p), StrL("CbxPrefetch"));
}

Str EngineCbx::GetImageData(int pageNo) {
    if (ReportIf(pageNo < 1 || pageNo > len(files))) {
        return {};
    }
    int fileId = files[pageNo - 1]->fileId;
    auto* fi = cbxArchive->GetFileDataById(fileId);
    PrefetchPageAfter(pageNo);
    if (!fi || !fi->data) {
        return {};
    }
    return Str(fi->data, fi->fileSizeUncompressed);
}

i64 EngineCbx::GetImageByteSize(int pageNo) {
    if ((pageNo < 1) || (pageNo > PageCount())) {
        return -1;
    }
    return files[pageNo - 1]->fileSizeUncompressed;
}

TempStr EngineCbx::GetPropertyTemp(DocProp prop) {
    if (prop == DocProp::Title) {
        return cip.propTitle;
    }

    if (prop == DocProp::Author) {
        if (len(cip.propAuthors) == 0) {
            return {};
        }
        return JoinTemp(&cip.propAuthors, StrL(", "));
    }

    if (prop == DocProp::CreationDate) {
        if (cip.year > 0 && cip.month > 0) {
            return fmt("%d/%d", cip.month, cip.year);
        }
        if (cip.year > 0) {
            return fmt("/%d", cip.year);
        }
        if (cip.month > 0) {
            return fmt("%d", cip.month);
        }
        return {};
    }
    if (prop == DocProp::Subject) {
        // TODO: replace with Prop_Summary
        return cip.propSummary;
    }

    return {};
}

// like AppTools' FormatFileSizeTransTemp ("6.20 MB (6,501,436 Bytes)") but with
// untranslated units: this file is also built into PdfPreview, which has
// neither AppTools nor translations
static TempStr FormatFileSizeUntranslatedTemp(i64 size) {
    TempStr n1 = str::FormatSizeShortTemp(size);
    TempStr n2 = str::FormatNumWithThousandSepTemp(size);
    return fmt("%s (%s Bytes)", n1, n2);
}

void EngineCbx::GetProperties(Props& propsOut) {
    EngineBase::GetProperties(propsOut);

    str::Builder filesStr;
    const auto& fileInfos = cbxArchive->GetFileInfos();
    int n = len(fileInfos);
    for (int i = 0; i < n; i++) {
        auto* fi = fileInfos[i];
        if (len(fi->name) == 0) {
            continue;
        }
        if (fi->isDir) {
            continue;
        }
        filesStr.AppendChar('\n');
        filesStr.Append(fi->name);
        if (fi->fileSizeUncompressed > 0) {
            filesStr.Append(StrL("  "));
            filesStr.Append(FormatFileSizeUntranslatedTemp(fi->fileSizeUncompressed));
        }
    }
    // show paths in Windows style (#5543)
    Str filesStrView = ToStr(filesStr);
    str::TransCharsInPlace(filesStrView, StrL("/"), StrL("\\"));
    AddProp(propsOut, DocProp::Files, str::DupTemp(filesStrView));
}

// SVG pages become display-list images, so they stay sharp at any zoom (#6364)
fz_image* EngineCbx::LoadFzImageForPage(fz_context* ctx, int pageNo) {
    if (ReportIf(pageNo < 1 || pageNo > len(files))) {
        return nullptr;
    }
    FileType kind = GuessFileTypeFromName(files[pageNo - 1]->name, true);
    if (FileType::Svg != kind) {
        return EngineImages::LoadFzImageForPage(ctx, pageNo);
    }
    Str data = GetImageData(pageNo);
    if (len(data) == 0) {
        return nullptr;
    }
    fz_image* img = nullptr;
    fz_buffer* buf = nullptr;
    fz_var(buf);
    fz_var(img);
    fz_try(ctx) {
        buf = fz_new_buffer_from_copied_data(ctx, (u8*)data.s, (size_t)data.len);
        img = fz_new_image_from_svg(ctx, buf, nullptr, nullptr);
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        img = nullptr;
    }
    return img;
}

Pixmap* EngineCbx::LoadPixmapForPage(int pageNo, bool& deleteAfterUse) {
    auto timeStart = TimeGet();
    Str img = GetImageData(pageNo);
    if (len(img) == 0) {
        logf("EngineCbx::LoadPixmapForPage(page: %d) failed\n", pageNo);
        return nullptr;
    }
    deleteAfterUse = true;
    auto* res = PixmapFromData(img);
    auto dur = TimeSinceInMs(timeStart);
    logf("EngineCbx::LoadPixmapForPage(page: %d) took %.2f ms\n", pageNo, dur);
    return res;
}

RectF EngineCbx::LoadMediabox(int pageNo) {
    if (ReportIf(pageNo < 1 || pageNo > len(files))) {
        return {};
    }
    int fileId = files[pageNo - 1]->fileId;

    // try to get image size from just the file header
    Str header = cbxArchive->GetFileDataPartById(fileId, kImageSizeFromDataPartialSize);
    PrefetchPageAfter(pageNo);
    if (len(header) > 0) {
        Size size = ImageSizeFromDataPortable(header, true);
        str::Free(header);
        if (!size.IsEmpty()) {
            return {0, 0, (float)size.dx, (float)size.dy};
        }
    }

    // fall back to getting the full image data
    Str img = GetImageData(pageNo);
    if (len(img) > 0) {
        Size size = ImageSizeFromDataPortable(img);
        if (!size.IsEmpty()) {
            return {0, 0, (float)size.dx, (float)size.dy};
        }
        // partial/corrupt header (e.g. dx>0 but dy==0) -- don't return that;
        // fall through to GetPage so we can use the actual decoded dimensions
        // and never hand back a zero-area mediabox (would div-by-zero in
        // CalcZoomReal).
        logf("EngineCbx::LoadMediabox: empty media box from header for page: %d\n", pageNo);
    }

    bool cacheFull = false;
    {
        ScopedRecursiveMutex scope(&cacheLock);
        cacheFull = kMaxImagePageCache == len(pageCache);
    }
    ImagePage* page = GetPage(pageNo, cacheFull);
    if (page) {
        int w = 0, h = 0;
        if (page->img) {
            // mupdf decoded the image; use its dimensions
            w = page->img->w;
            h = page->img->h;
            if (page->img->scalable && page->img->xres > 0 && page->img->yres > 0) {
                // SVG: mupdf sizes it at 96 dpi; use SVG units, like a standalone .svg
                w = (int)roundf(w * 72.f / page->img->xres);
                h = (int)roundf(h * 72.f / page->img->yres);
            }
            uint8_t orientation = page->img->orientation;
            if (orientation != 0 && (orientation & 1) == 0) {
                std::swap(w, h);
            }
        } else if (page->pixmap) {
            w = page->pixmap->width;
            h = page->pixmap->height;
        }
        DropPage(page, false);
        if (w > 0 && h > 0) {
            return {0, 0, (float)w, (float)h};
        }
    }

    // use A4-like dimensions (at 96 DPI) as fallback for failed pages.
    // Important: this MUST be non-empty -- DisplayModel::CalcZoomReal divides
    // by the mediabox, and a zero-area box trips a debug-break assertion.
    return {0, 0, 595, 842};
}

EngineBase* EngineCbx::CreateFromFile(Str path, Str password, Archive::Format* formatOut, bool* isEncryptedOut,
                                      FileType hintType, Str realPath) {
    auto timeStart = TimeGet();
    Archive* archive = new Archive();
    archive->password = str::Dup(password);

    // realPath is a local copy of a file that lives on a slow drive (see
    // caller in EngineCreate.cpp). We open the archive from there but
    // still surface `path` as the logical file path.
    Str openPath = realPath ? realPath : path;

    // The compressed file size does not bound the memory needed to expand it.
    // Load individual pages on demand instead.
    auto hint = Archive::RarHint::Detect;
    if (hintType != FileType::Unknown) {
        hint = hintType == FileType::Rar ? Archive::RarHint::Rar : Archive::RarHint::Other;
    }
    if (!archive->Open(openPath, /*eagerLoad=*/false, hint)) {
        delete archive;
        return nullptr;
    }
    if (formatOut) {
        *formatOut = archive->format;
    }
    if (isEncryptedOut) {
        *isEncryptedOut = archive->isEncrypted;
    }
    logf("EngineCbx::CreateFromFile(): opening archive took %.2f\n", TimeSinceInMs(timeStart));

    auto* engine = new EngineCbx(archive);
    if (realPath) {
        engine->physicalPath = str::Dup(realPath);
    }
    if (engine->LoadFromFile(path)) {
        return engine;
    }
    SafeEngineRelease(&engine);
    return nullptr;
}

EngineBase* EngineCbx::CreateFromData(Str data) {
    // libarchive auto-detects the container. Keep the compressed bytes and
    // extract pages on demand — uncompressed size can far exceed the file.
    Archive* archive = new Archive();
    if (!archive->OpenFromData(data, /*eagerLoad=*/false)) {
        delete archive;
        return nullptr;
    }
    EngineCbx* engine = new EngineCbx(archive);
    if (engine->FinishLoading()) {
        return engine;
    }
    SafeEngineRelease(&engine);
    return nullptr;
}

static FileType cbxTypes[] = {
    FileType::Cbz, FileType::Cbr, FileType::Cb7,    FileType::Cbt,
    FileType::Zip, FileType::Rar, FileType::SevenZ, FileType::Tar,
};

bool IsEngineCbxSupportedFileType(FileType kind) {
    return FileTypeIndexOf(cbxTypes, dimof(cbxTypes), kind) >= 0;
}

EngineBase* CreateEngineCbxFromFile(Str path, PasswordUI* pwdUI, FileType hintType, Str realPath) {
    Archive::Format fmt = Archive::Format::Unknown;
    bool isEncrypted = false;
    EngineBase* engine = EngineCbx::CreateFromFile(path, {}, &fmt, &isEncrypted, hintType, realPath);
    if (engine || !pwdUI) {
        return engine;
    }
    if (!isEncrypted) {
        return nullptr;
    }
    // libarchive can't decrypt 7z archives, so don't prompt for password
    if (fmt == Archive::Format::SevenZip || fmt == Archive::Format::Unknown) {
        logf("CreateEngineCbxFromFile: encrypted 7z/unknown not supported\n");
        return nullptr;
    }
    // if opening failed, try with password
    // archive might be password-protected
    bool saveKey = false;
    for (;;) {
        Str pwd = pwdUI->GetPassword(path, nullptr, nullptr, &saveKey);
        if (len(pwd) == 0) {
            return {}; // user cancelled
        }
        engine = EngineCbx::CreateFromFile(path, pwd, nullptr, nullptr, hintType, realPath);
        str::Free(pwd);
        if (engine) {
            return engine;
        }
    }
}

EngineBase* CreateEngineCbxFromData(Str data) {
    return EngineCbx::CreateFromData(data);
}

// Comic archive bookmarks are synthesized from file / folder names unless they
// come from ComicInfo.xml; only those are worth showing the sidebar for (#6244).
bool EngineCbxHasComicInfoToc(EngineBase* engine) {
    return IsOfKind(engine, kindEngineComicBooks) && ((EngineCbx*)engine)->tocFromComicInfo;
}

bool IsEngineImages(EngineBase* engine) {
    return IsOfKind(engine, kindEngineImage) || IsOfKind(engine, kindEngineImageDir) ||
           IsOfKind(engine, kindEngineComicBooks);
}

void EngineImagesGetImageProperties(EngineBase* engine, int pageNo, Props& propsOut) {
    if (!IsEngineImages(engine)) {
        return;
    }
    ((EngineImages*)engine)->GetImageProperties(pageNo, propsOut);
}

// Image base name and uncompressed size for page-info tip; does not decode.
// Returns false when engine is not an image collection or pageNo is invalid.
bool EngineImagesGetPageFileInfo(EngineBase* engine, int pageNo, TempStr* nameOut, i64* sizeOut) {
    if (!IsEngineImages(engine) || pageNo < 1 || pageNo > engine->PageCount()) {
        return false;
    }
    auto* e = (EngineImages*)engine;
    if (nameOut) {
        TempStr pathOrName = e->GetImagePathTemp(pageNo);
        *nameOut = pathOrName ? path::GetBaseNameTemp(pathOrName) : TempStr{};
        // single-image engine: path is the document itself; still report the base name
        if (len(*nameOut) == 0) {
            Str fp = engine->FilePath();
            *nameOut = fp ? path::GetBaseNameTemp(fp) : TempStr{};
        }
    }
    if (sizeOut) {
        *sizeOut = e->GetImageByteSize(pageNo);
    }
    return true;
}

// The file on disk that is exactly this page: an image file with one page or a
// file in an image folder. Empty e.g. for a page of a comic book or of a
// multi-page TIFF.
TempStr EngineImagesGetPageFilePathTemp(EngineBase* engine, int pageNo) {
    if (!engine || pageNo < 1 || pageNo > engine->PageCount()) {
        return {};
    }
    TempStr path;
    if (engine->kind == kindEngineImage && engine->PageCount() == 1) {
        path = str::DupTemp(engine->FilePath());
    } else if (engine->kind == kindEngineImageDir) {
        path = ((EngineImages*)engine)->GetImagePathTemp(pageNo);
    }
    return len(path) > 0 && file::Exists(path) ? path : TempStr{};
}

Str EngineImagesGetImageData(EngineBase* engine, int pageNo) {
    if (!IsEngineImages(engine) || pageNo < 1 || pageNo > engine->PageCount()) {
        return {};
    }
    return ((EngineImages*)engine)->GetImageData(pageNo);
}
