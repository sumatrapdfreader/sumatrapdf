/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"

#include <float.h>

extern "C" {
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
}

#include "PdfCad.h"

// CAD/engineering-drawing enhancement mode. Set by the app from the
// EngineeringDrawingEnhance pref; PdfPreview/PdfFilter and the macOS app don't
// link Settings, so they keep the default (Off), which also skips the
// per-document detection pass.
static EngineeringDrawingEnhanceMode gCadEnhanceMode = EngineeringDrawingEnhanceMode::Off;

// Parse the EngineeringDrawingEnhance pref ("off", "auto" or "on").
void SetEngineeringDrawingEnhanceMode(Str mode) {
    static constexpr SeqStrings names = "off\0auto\0on\0";
    int idx = SeqStrIndexI(names, mode);
    gCadEnhanceMode = idx < 0 ? EngineeringDrawingEnhanceMode::Off : (EngineeringDrawingEnhanceMode)idx;
}

EngineeringDrawingEnhanceMode GetEngineeringDrawingEnhanceMode() {
    return gCadEnhanceMode;
}

const char* CadEnhanceReasonName(CadEnhanceReason reason) {
    // Names follow CadEnhanceReason order.
    static constexpr const char* names[] = {"none", "PDF/E", "metadata", "heuristic", "raster-image"};
    u32 idx = (u32)reason;
    return idx < dimof(names) ? names[idx] : names[(int)CadEnhanceReason::None];
}

// The manual toggle wins over the global mode, which wins over auto-detection.
bool CadEnhanceEnabledForEngine(const CadDetectResult& detect, CadEnhanceOverride overrideState) {
    if (overrideState != CadEnhanceOverride::Unset) {
        return overrideState == CadEnhanceOverride::ForceOn;
    }
    EngineeringDrawingEnhanceMode mode = GetEngineeringDrawingEnhanceMode();
    if (mode == EngineeringDrawingEnhanceMode::Off || mode == EngineeringDrawingEnhanceMode::On) {
        return mode == EngineeringDrawingEnhanceMode::On;
    }
    return detect.enable;
}

static bool ContainsAnyI(Str haystack, SeqStrings needles) {
    if (len(haystack) == 0) {
        return false;
    }
    for (Str needle = SeqStrFirst(needles); needle; needle = SeqStrNext(needle)) {
        if (str::ContainsI(haystack, needle)) {
            return true;
        }
    }
    return false;
}

// Creator/Producer values of CAD authoring tools and CAD-to-PDF converters.
static constexpr SeqStrings kMetadataStrong =
    "autocad\0dwg to pdf\0dwg trueview\0revit\0microstation\0solidworks\0catia\0 creo\0 nx \0zwcad\0"
    "gstarcad\0浩辰\0中望\0bluebeam\0pdffactory\0tekla\0sketchup\0archicad\0vectorworks\0bentley\0";

static constexpr SeqStrings kMetadataWeak =
    "cad\0dwg\0plot\0engineering\0layout\0draft\0mechanical\0architect\0screenshot\0screen capture\0"
    "snipaste\0截图\0wps\0";

// Producers that never emit CAD drawings; a match disables detection, except for
// pages of thousands of hairlines (kBlacklistOverrideStrokes).
static constexpr SeqStrings kMetadataBlacklist =
    "microsoft word\0libreoffice\0openoffice\0indesign\0itext\0pdflatex\0xelatex\0lualatex\0latex\0"
    " prince\0chrome\0skia/pdf\0mozilla\0calibre\0epub\0powerpoint\0excel\0onenote\0doctotext\0";

// Consume XMP while its stream buffer is alive; unreadable metadata is ignored.
template <typename Fn>
static void WithXmpData(fz_context* ctx, pdf_obj* meta, Fn consume) {
    if (!meta) {
        return;
    }
    fz_buffer* buf = nullptr;
    fz_var(buf);
    fz_try(ctx) {
        buf = pdf_load_stream(ctx, meta);
        unsigned char* data = nullptr;
        size_t size = fz_buffer_storage(ctx, buf, &data);
        if (data && size > 0) {
            consume(Str((const char*)data, (int)size));
        }
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
}

// PDF/E is the ISO profile for engineering documents; its marker alone is proof.
static bool HasPdfEMarker(fz_context* ctx, pdf_document* doc) {
    pdf_obj* trailer = pdf_trailer(ctx, doc);
    pdf_obj* info = pdf_dict_get(ctx, trailer, PDF_NAME(Info));
    if (pdf_is_string(ctx, pdf_dict_gets(ctx, info, "ISO_PDFEVersion"))) {
        return true;
    }

    pdf_obj* root = pdf_dict_get(ctx, trailer, PDF_NAME(Root));
    pdf_obj* meta = pdf_dict_get(ctx, root, PDF_NAME(Metadata));
    bool found = false;
    WithXmpData(ctx, meta, [&](Str xmp) {
        found = str::Contains(xmp, StrL("pdfe:ISO_PDFEVersion")) || str::Contains(xmp, StrL("PDF/E-1")) ||
                str::Contains(xmp, StrL("PDF/E-2"));
    });
    return found;
}

struct CadMetadataScore {
    int score = 0;
    bool strong = false;
    bool blacklisted = false;
};

static void ScoreMetadataField(Str field, CadMetadataScore* acc) {
    if (len(field) == 0) {
        return;
    }
    if (ContainsAnyI(field, kMetadataBlacklist)) {
        acc->blacklisted = true;
        return;
    }
    if (ContainsAnyI(field, kMetadataStrong)) {
        acc->strong = true;
        acc->score += 40;
    } else if (ContainsAnyI(field, kMetadataWeak)) {
        acc->score += 15;
    }
}

// Score Creator/Producer and the XMP metadata stream against the keyword lists.
// A blacklist hit returns -100.
static int ScoreMetadata(fz_context* ctx, pdf_document* doc, bool* strongMatchOut) {
    CadMetadataScore acc;
    pdf_obj* trailer = pdf_trailer(ctx, doc);
    pdf_obj* info = pdf_dict_get(ctx, trailer, PDF_NAME(Info));
    ScoreMetadataField(Str(pdf_dict_get_text_string(ctx, info, PDF_NAME(Creator))), &acc);
    ScoreMetadataField(Str(pdf_dict_get_text_string(ctx, info, PDF_NAME(Producer))), &acc);

    pdf_obj* root = pdf_dict_get(ctx, trailer, PDF_NAME(Root));
    pdf_obj* meta = pdf_dict_get(ctx, root, PDF_NAME(Metadata));
    if (!acc.blacklisted) {
        WithXmpData(ctx, meta, [&](Str xmp) { ScoreMetadataField(xmp, &acc); });
    }

    *strongMatchOut = acc.strong;
    if (acc.blacklisted) {
        return -100;
    }
    return acc.score;
}

// Per-page content statistics collected by the analysis device.
struct CadPageStats {
    int strokes = 0;
    int fills = 0;
    int textOps = 0;
    int grayStrokes = 0;
    int thinStrokes = 0;
    float maxImageCoverage = 0.f;
    // how much of the page-size image is near-white paper, 0..1
    float bigImageWhite = 1.f;
    float pageArea = 0.f;
};

typedef struct {
    fz_device super;
    CadPageStats* stats;
} cad_analysis_device;

static float CadRectArea(fz_rect r) {
    if (fz_is_empty_rect(r) || fz_is_infinite_rect(r)) {
        return 0.f;
    }
    return (r.x1 - r.x0) * (r.y1 - r.y0);
}

// Mid-luminance, low-chroma colors typical of CAD line work.
static bool CadIsGrayRgb(float r, float g, float b) {
    float maxC = std::max({r, g, b});
    float minC = std::min({r, g, b});
    float lum = (0.2126f * r) + (0.7152f * g) + (0.0722f * b);
    float chroma = maxC - minC;
    if (chroma > 0.12f) {
        return false;
    }
    return lum >= 0.38f && lum <= 0.88f;
}

static void CadNoteStroke(fz_context* ctx, CadPageStats* stats, const fz_stroke_state* stroke,
                          fz_colorspace* colorspace, const float* color, fz_color_params colorParams) {
    float rgb[FZ_MAX_COLORS] = {};
    fz_convert_color(ctx, colorspace, color, fz_device_rgb(ctx), rgb, colorspace, colorParams);
    stats->strokes++;
    if (CadIsGrayRgb(rgb[0], rgb[1], rgb[2])) {
        stats->grayStrokes++;
    }
    if (stroke && stroke->linewidth <= 0.25f) {
        stats->thinStrokes++;
    }
}

static void cad_analysis_stroke_path(fz_context* ctx, fz_device* dev, const fz_path* /*path*/,
                                     const fz_stroke_state* stroke, fz_matrix /*ctm*/, fz_colorspace* colorspace,
                                     const float* color, float /*alpha*/, fz_color_params color_params) {
    cad_analysis_device* d = (cad_analysis_device*)dev;
    CadNoteStroke(ctx, d->stats, stroke, colorspace, color, color_params);
}

static void cad_analysis_fill_path(fz_context* /*ctx*/, fz_device* dev, const fz_path* /*path*/, int /*even_odd*/,
                                   fz_matrix /*ctm*/, fz_colorspace* /*colorspace*/, const float* /*color*/,
                                   float /*alpha*/, fz_color_params /*color_params*/) {
    cad_analysis_device* d = (cad_analysis_device*)dev;
    d->stats->fills++;
}

static void cad_analysis_fill_text(fz_context* ctx, fz_device* dev, const fz_text* /*text*/, fz_matrix /*ctm*/,
                                   fz_colorspace* colorspace, const float* color, float /*alpha*/,
                                   fz_color_params color_params) {
    cad_analysis_device* d = (cad_analysis_device*)dev;
    d->stats->textOps++;
    CadNoteStroke(ctx, d->stats, nullptr, colorspace, color, color_params);
}

static void cad_analysis_stroke_text(fz_context* ctx, fz_device* dev, const fz_text* text,
                                     const fz_stroke_state* /*stroke*/, fz_matrix ctm, fz_colorspace* colorspace,
                                     const float* color, float alpha, fz_color_params color_params) {
    cad_analysis_fill_text(ctx, dev, text, ctm, colorspace, color, alpha, color_params);
}

// Image coverage of a page that makes it a raster CAD candidate.
constexpr float kRasterCadCoverage = 0.80f;

// Fraction of the image's pixels that are near-white, from a small decode.
// Raster CAD is line work on white paper; a scan or photo is not (#6361).
static float CadImageWhiteFraction(fz_context* ctx, fz_image* image) {
    constexpr int kSampleDx = 128;
    constexpr int kWhite = 230;
    fz_pixmap* pix = nullptr;
    fz_var(pix);
    float res = 1.f;
    fz_try(ctx) {
        int w = kSampleDx;
        int h = kSampleDx;
        pix = fz_get_pixmap_from_image(ctx, image, nullptr, nullptr, &w, &h);
        // gray and RGB are read as they are, anything else as RGB
        bool isGray = pix->colorspace && fz_colorspace_n(ctx, pix->colorspace) == 1;
        if (pix->colorspace && !isGray && !fz_colorspace_is_rgb(ctx, pix->colorspace)) {
            fz_pixmap* rgb =
                fz_convert_pixmap(ctx, pix, fz_device_rgb(ctx), nullptr, nullptr, fz_default_color_params, 1);
            fz_drop_pixmap(ctx, pix);
            pix = rgb;
        }
        int nColors = pix->n - pix->alpha;
        int white = 0;
        for (int y = 0; y < pix->h; y++) {
            const u8* p = pix->samples + ((size_t)y * pix->stride);
            for (int x = 0; x < pix->w; x++, p += pix->n) {
                bool isWhite = true;
                for (int c = 0; c < nColors; c++) {
                    isWhite = isWhite && p[c] >= kWhite;
                }
                white += isWhite ? 1 : 0;
            }
        }
        int total = pix->w * pix->h;
        res = total > 0 ? (float)white / (float)total : 1.f;
    }
    fz_always(ctx) {
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return res;
}

static void cad_analysis_fill_image(fz_context* ctx, fz_device* dev, fz_image* image, fz_matrix ctm, float /*alpha*/,
                                    fz_color_params /*color_params*/) {
    cad_analysis_device* d = (cad_analysis_device*)dev;
    fz_rect bbox = fz_transform_rect(fz_unit_rect, ctm);
    if (d->stats->pageArea <= 0.f) {
        return;
    }
    float coverage = CadRectArea(bbox) / d->stats->pageArea;
    if (coverage >= kRasterCadCoverage && coverage > d->stats->maxImageCoverage) {
        d->stats->bigImageWhite = CadImageWhiteFraction(ctx, image);
    }
    d->stats->maxImageCoverage = std::max(coverage, d->stats->maxImageCoverage);
}

static fz_device* NewCadAnalysisDevice(fz_context* ctx, CadPageStats* stats) {
    cad_analysis_device* d = fz_new_derived_device(ctx, cad_analysis_device);
    d->super.stroke_path = cad_analysis_stroke_path;
    d->super.fill_path = cad_analysis_fill_path;
    d->super.fill_text = cad_analysis_fill_text;
    d->super.stroke_text = cad_analysis_stroke_text;
    d->super.fill_image = cad_analysis_fill_image;
    d->stats = stats;
    return &d->super;
}

static int CountOcgLayers(fz_context* ctx, pdf_document* doc) {
    pdf_obj* trailer = pdf_trailer(ctx, doc);
    pdf_obj* root = pdf_dict_get(ctx, trailer, PDF_NAME(Root));
    pdf_obj* ocp = pdf_dict_get(ctx, root, PDF_NAME(OCProperties));
    pdf_obj* ocgs = pdf_dict_get(ctx, ocp, PDF_NAME(OCGs));
    return pdf_array_len(ctx, ocgs);
}

// Square annotations are common markup in reviewed engineering drawings.
static int CountSquareAnnots(fz_context* ctx, pdf_document* doc, int pageCount) {
    int count = 0;
    int pages = pageCount > 3 ? 3 : pageCount;
    for (int i = 0; i < pages; i++) {
        pdf_obj* pageObj = pdf_lookup_page_obj(ctx, doc, i);
        pdf_obj* annots = pdf_dict_get(ctx, pageObj, PDF_NAME(Annots));
        int n = pdf_array_len(ctx, annots);
        for (int j = 0; j < n; j++) {
            pdf_obj* annot = pdf_array_get(ctx, annots, j);
            pdf_obj* subtype = pdf_dict_get(ctx, annot, PDF_NAME(Subtype));
            if (pdf_name_eq(ctx, subtype, PDF_NAME(Square))) {
                count++;
            }
        }
    }
    return count;
}

// Run one page's content stream through the analysis device, accumulating
// into <stats> (which the device references directly).
static void AnalyzePage(fz_context* ctx, pdf_document* doc, int pageNo, CadPageStats* stats) {
    pdf_page* page = nullptr;
    fz_device* dev = nullptr;
    fz_var(page);
    fz_var(dev);
    fz_try(ctx) {
        page = pdf_load_page(ctx, doc, pageNo);
        dev = NewCadAnalysisDevice(ctx, stats);
        pdf_run_page_contents(ctx, page, dev, fz_identity, nullptr);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_page(ctx, (fz_page*)page);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

// Strokes on the sampled pages needed for page content to override a
// blacklisted producer. Text documents with table rules have hundreds, CAD
// sheets tens of thousands.
constexpr int kBlacklistOverrideStrokes = 2000;

// Score page content: CAD drawings are dominated by thin, gray, unfilled
// strokes with little text, often on large pages with OCG layers.
static int ScoreHeuristic(fz_context* ctx, pdf_document* doc, int pageCount, float maxPageSide, bool* rasterDominantOut,
                          bool* hairlineVectorOut, int* strokesOut) {
    CadPageStats stats;
    stats.pageArea = maxPageSide * maxPageSide;
    int pages = pageCount > 2 ? 2 : pageCount;
    for (int i = 0; i < pages; i++) {
        AnalyzePage(ctx, doc, i, &stats);
    }
    *strokesOut = stats.strokes;

    int score = 0;
    int strokeFillDenom = stats.strokes + stats.fills;
    float strokeFillRatio = strokeFillDenom > 0 ? (float)stats.strokes / (float)strokeFillDenom : 0.f;
    if (strokeFillRatio > 0.85f) {
        score += 25;
    }

    float grayRatio = stats.strokes > 0 ? (float)stats.grayStrokes / (float)stats.strokes : 0.f;
    if (grayRatio > 0.30f) {
        score += 25;
    }

    float thinRatio = stats.strokes > 0 ? (float)stats.thinStrokes / (float)stats.strokes : 0.f;
    if (thinRatio > 0.20f) {
        score += 15;
    }

    if (CountOcgLayers(ctx, doc) >= 2) {
        score += 15;
    }

    // A4 landscape and larger
    if (maxPageSide >= 842.f) {
        score += 10;
    }

    float textStrokeRatio = stats.strokes > 0 ? (float)stats.textOps / (float)stats.strokes : 0.f;
    if (textStrokeRatio < 0.15f) {
        score += 10;
    }

    int squareAnnots = CountSquareAnnots(ctx, doc, pageCount);
    if (squareAnnots > 20) {
        score += 5;
    }

    // Text-heavy documents with many fills are most likely not drawings.
    if (stats.textOps > 500 && strokeFillRatio < 0.5f) {
        score -= 30;
    }

    // Illustrated books / art catalogs: prominent images with normal text (not CAD).
    // Without this, full-bleed scanned pages look like "raster CAD" and the
    // grayscale enhance pass ruins color (Sumatra #5806; sumatrapdf-plus 3.5.16).
    if (stats.maxImageCoverage >= 0.15f && stats.textOps >= 40) {
        score -= 65;
    }
    if (pageCount >= 80 && stats.maxImageCoverage >= 0.12f && stats.textOps >= 25) {
        score -= 40;
    }

    // Hairline vector exports (e.g. WPS "print to PDF" from a CAD screenshot):
    // dense 0.05pt strokes, almost no embedded bitmap.
    bool hairlineCad =
        stats.maxImageCoverage < 0.05f && stats.strokes >= 40 && thinRatio > 0.25f && strokeFillRatio > 0.55f;
    if (hairlineCad) {
        score += 35;
        if (hairlineVectorOut) {
            *hairlineVectorOut = true;
        }
    }

    // Screenshot / raster CAD: one large image per page, almost no vector content,
    // mostly white paper (the enhancement grays everything that isn't white).
    bool rasterCad = stats.maxImageCoverage >= kRasterCadCoverage && stats.strokes + stats.fills < 50 &&
                     stats.textOps < 200 && stats.bigImageWhite >= 0.50f;
    if (rasterCad) {
        if (pageCount > 30) {
            // Full-bleed cover art in multi-page books mimics raster CAD; do not
            // treat as engineering scan (would gray-enhance photos/artwork).
            score -= 70;
        } else {
            score += 55;
            if (rasterDominantOut) {
                *rasterDominantOut = true;
            }
        }
    } else if (stats.maxImageCoverage > 0.5f) {
        score -= 40;
    }

    return score;
}

// Decide whether <doc> looks like a CAD / engineering drawing. Checked in
// order of confidence: PDF/E marker, then authoring-tool metadata, then
// content heuristics on the first pages.
CadDetectResult DetectCadPdf(fz_context* ctx, pdf_document* doc) {
    CadDetectResult res;
    if (!ctx || !doc) {
        return res;
    }

    if (HasPdfEMarker(ctx, doc)) {
        res.enable = true;
        res.reason = CadEnhanceReason::Pdfe;
        res.score = 100;
        return res;
    }

    bool strongMetadata = false;
    int metadataScore = ScoreMetadata(ctx, doc, &strongMetadata);
    // A blacklisted producer is not proof of a text document: CAD sheets are
    // often merged or stamped with a PDF library such as iText. Only page content
    // can outvote it, not a CAD name in the other field: some of those are PDF
    // printers (pdfFactory), which print Word documents too.
    bool blacklisted = metadataScore <= -100;
    if (strongMetadata && !blacklisted) {
        res.enable = true;
        res.reason = CadEnhanceReason::Metadata;
        res.score = metadataScore;
        return res;
    }

    int pageCount = pdf_count_pages(ctx, doc);
    float maxPageSide = 0.f;
    int samplePages = pageCount > 3 ? 3 : pageCount;
    for (int i = 0; i < samplePages; i++) {
        pdf_page* page = nullptr;
        fz_var(page);
        fz_try(ctx) {
            page = pdf_load_page(ctx, doc, i);
            fz_rect bounds = pdf_bound_page(ctx, page, FZ_CROP_BOX);
            float side = bounds.x1 - bounds.x0;
            float sideY = bounds.y1 - bounds.y0;
            side = std::max(sideY, side);
            maxPageSide = std::max(side, maxPageSide);
        }
        fz_always(ctx) {
            fz_drop_page(ctx, (fz_page*)page);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
        }
    }

    bool rasterDominant = false;
    bool hairlineVector = false;
    int heuristicScore = 0;
    int strokes = 0;
    fz_var(heuristicScore);
    fz_var(strokes);
    fz_try(ctx) {
        heuristicScore = ScoreHeuristic(ctx, doc, pageCount, maxPageSide, &rasterDominant, &hairlineVector, &strokes);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    if (blacklisted) {
        if (hairlineVector && strokes >= kBlacklistOverrideStrokes && heuristicScore >= 80) {
            res.enable = true;
            res.reason = CadEnhanceReason::Heuristic;
            res.score = heuristicScore;
            res.hairlineVector = true;
        }
        return res;
    }
    res.score = heuristicScore + metadataScore;
    res.rasterDominant = rasterDominant;
    res.hairlineVector = hairlineVector;
    if (rasterDominant && res.score >= 45) {
        res.enable = true;
        res.reason = CadEnhanceReason::RasterImage;
        return res;
    }
    if (res.score >= 60 || (res.score >= 45 && (hairlineVector || metadataScore > 0))) {
        res.enable = true;
        res.reason = CadEnhanceReason::Heuristic;
    }
    return res;
}

// Darken CAD-export grays without changing text geometry.
static bool CadIsNeutralGray(float r, float g, float b, float* outLum) {
    float maxC = std::max({r, g, b});
    float minC = std::min({r, g, b});
    float lum = (0.2126f * r) + (0.7152f * g) + (0.0722f * b);
    if (outLum) {
        *outLum = lum;
    }
    float chroma = maxC - minC;
    if (chroma > 0.14f) {
        return false;
    }
    return lum >= 0.48f && lum <= 0.86f;
}

static float CadMatrixExpansion(fz_matrix ctm) {
    return sqrtf((ctm.a * ctm.a) + (ctm.b * ctm.b));
}

// Stronger when zoomed out (small CTM expansion), none when zoomed in.
static float CadEnhanceBlendForExpansion(float expansion) {
    if (expansion < 0.001f) {
        expansion = 1.f;
    }
    float blend = (0.84f - expansion) / 0.60f;
    blend = limitValue(blend, 0.f, 1.f);
    return blend;
}

static void CadBlendRgb(float r, float g, float b, float mr, float mg, float mb, float blend, float* outR, float* outG,
                        float* outB) {
    *outR = r + ((mr - r) * blend);
    *outG = g + ((mg - g) * blend);
    *outB = b + ((mb - b) * blend);
}

// Map typical CAD export grays toward Acrobat-like darker strokes (not pure black).
static void CadAcrobatGrayRgb(float r, float g, float b, float* outR, float* outG, float* outB) {
    float lum;
    if (!CadIsNeutralGray(r, g, b, &lum) || lum <= 0.50f) {
        *outR = r;
        *outG = g;
        *outB = b;
        return;
    }
    float t = (lum - 0.50f) / 0.32f;
    t = std::min(t, 1.f);
    float targetLum = 0.15f + (t * 0.21f);
    float scale = targetLum / lum;
    *outR = r * scale;
    *outG = g * scale;
    *outB = b * scale;
}

static void CadMapColor(fz_context* ctx, fz_colorspace* cs, const float* color, fz_color_params colorParams,
                        fz_matrix ctm, float* mapped) {
    float rgb[FZ_MAX_COLORS] = {};
    fz_colorspace* ds = fz_device_rgb(ctx);
    fz_convert_color(ctx, cs, color, ds, rgb, cs, colorParams);
    float enhanced[FZ_MAX_COLORS] = {};
    CadAcrobatGrayRgb(rgb[0], rgb[1], rgb[2], &enhanced[0], &enhanced[1], &enhanced[2]);
    float blend = CadEnhanceBlendForExpansion(CadMatrixExpansion(ctm));
    CadBlendRgb(rgb[0], rgb[1], rgb[2], enhanced[0], enhanced[1], enhanced[2], blend, &mapped[0], &mapped[1],
                &mapped[2]);
}

static void cad_stroke_path(fz_context* ctx, fz_device* dev, const fz_path* path, const fz_stroke_state* stroke,
                            fz_matrix ctm, fz_colorspace* colorspace, const float* color, float alpha,
                            fz_color_params color_params) {
    float mapped[FZ_MAX_COLORS] = {};
    CadMapColor(ctx, colorspace, color, color_params, ctm, mapped);
    fz_stroke_path(ctx, dev->passthrough, path, stroke, ctm, fz_device_rgb(ctx), mapped, alpha, color_params);
}

static void cad_fill_text(fz_context* ctx, fz_device* dev, const fz_text* text, fz_matrix ctm,
                          fz_colorspace* colorspace, const float* color, float alpha, fz_color_params color_params) {
    float mapped[FZ_MAX_COLORS] = {};
    CadMapColor(ctx, colorspace, color, color_params, ctm, mapped);
    fz_fill_text(ctx, dev->passthrough, text, ctm, fz_device_rgb(ctx), mapped, alpha, color_params);
}

static void cad_stroke_text(fz_context* ctx, fz_device* dev, const fz_text* text, const fz_stroke_state* stroke,
                            fz_matrix ctm, fz_colorspace* colorspace, const float* color, float alpha,
                            fz_color_params color_params) {
    float mapped[FZ_MAX_COLORS] = {};
    CadMapColor(ctx, colorspace, color, color_params, ctm, mapped);
    fz_stroke_text(ctx, dev->passthrough, text, stroke, ctm, fz_device_rgb(ctx), mapped, alpha, color_params);
}

// device pixels: below this on its shorter side, a filled path is a line an
// exporter drew as a thin rectangle rather than a region
constexpr float kCadFillLineMaxDy = 4.0f;

// This device darkens grays so thin CAD lines stay readable when zoomed out.
// Exporters do draw lines as thin filled rectangles, so fills can't be skipped
// outright, but a fill that covers real area is a region -- a building, a hatch
// block, a legend swatch -- and Acrobat leaves its gray alone. Darkening those
// too turned mid-grays near-black: 0.6 gray rendered as 54 and 0.8 gray as 88
// (issue #5937).
static bool CadFillIsLineLike(fz_context* ctx, const fz_path* path, fz_matrix ctm) {
    fz_rect r = fz_bound_path(ctx, path, nullptr, ctm);
    float dx = r.x1 - r.x0;
    float dy = r.y1 - r.y0;
    return std::min(dx, dy) <= kCadFillLineMaxDy;
}

static void cad_fill_path(fz_context* ctx, fz_device* dev, const fz_path* path, int even_odd, fz_matrix ctm,
                          fz_colorspace* colorspace, const float* color, float alpha, fz_color_params color_params) {
    if (!CadFillIsLineLike(ctx, path, ctm)) {
        fz_fill_path(ctx, dev->passthrough, path, even_odd, ctm, colorspace, color, alpha, color_params);
        return;
    }
    float mapped[FZ_MAX_COLORS] = {};
    CadMapColor(ctx, colorspace, color, color_params, ctm, mapped);
    fz_fill_path(ctx, dev->passthrough, path, even_odd, ctm, fz_device_rgb(ctx), mapped, alpha, color_params);
}

// Wrap <inner> in the CAD-enhancing pass-through device. Takes ownership of
// <inner>: dropping the wrapper drops it.
fz_device* PdfCadEnhanceWrapDevice(fz_context* ctx, fz_device* inner) {
    fz_device* dev = fz_new_passthrough_device_of_size(ctx, inner, sizeof(fz_device));
    fz_drop_device(ctx, inner);

    dev->fill_path = cad_fill_path;
    dev->stroke_path = cad_stroke_path;
    dev->fill_text = cad_fill_text;
    dev->stroke_text = cad_stroke_text;
    return dev;
}

// Render threads take one snapshot per page. ShowLineWeights off overrides
// the saved level without losing it.
static AtomicInt gLineWeightLevel = 10;

void SetLineWeightLevel(int level) {
    AtomicIntSet(&gLineWeightLevel, level);
}

int GetLineWeightLevel() {
    return AtomicIntGet(&gLineWeightLevel);
}

struct LineWeightDevice {
    fz_device super;
    float weight;
    // the draw device's transform: page space to device pixels
    fz_matrix deviceCtm;
    fz_matrix deviceInv;
};

// copies a path into device space, the points it passes through on pixel centers
struct HairlineSnap {
    fz_path* out;
    fz_matrix toDevice;
};

static fz_point HairlineDevicePt(HairlineSnap* s, float x, float y) {
    return fz_transform_point(fz_make_point(x, y), s->toDevice);
}

// the middle of the pixel: a 1px line there fills one pixel row (or column)
// instead of spreading over two half-gray ones (#6567)
static fz_point HairlineSnapPt(HairlineSnap* s, float x, float y) {
    fz_point p = HairlineDevicePt(s, x, y);
    return fz_make_point(floorf(p.x) + 0.5f, floorf(p.y) + 0.5f);
}

static void hairline_moveto(fz_context* ctx, void* arg, float x, float y) {
    auto* s = (HairlineSnap*)arg;
    fz_point p = HairlineSnapPt(s, x, y);
    fz_moveto(ctx, s->out, p.x, p.y);
}

static void hairline_lineto(fz_context* ctx, void* arg, float x, float y) {
    auto* s = (HairlineSnap*)arg;
    fz_point p = HairlineSnapPt(s, x, y);
    fz_lineto(ctx, s->out, p.x, p.y);
}

// control points keep their place: snapping them would bend the curve
static void hairline_curveto(fz_context* ctx, void* arg, float x1, float y1, float x2, float y2, float x3, float y3) {
    auto* s = (HairlineSnap*)arg;
    fz_point c1 = HairlineDevicePt(s, x1, y1);
    fz_point c2 = HairlineDevicePt(s, x2, y2);
    fz_point p = HairlineSnapPt(s, x3, y3);
    fz_curveto(ctx, s->out, c1.x, c1.y, c2.x, c2.y, p.x, p.y);
}

static void hairline_closepath(fz_context* ctx, void* arg) {
    fz_closepath(ctx, ((HairlineSnap*)arg)->out);
}

static void line_weight_stroke_path(fz_context* ctx, fz_device* dev, const fz_path* path, const fz_stroke_state* stroke,
                                    fz_matrix ctm, fz_colorspace* colorspace, const float* color, float alpha,
                                    fz_color_params color_params) {
    auto* ldev = (LineWeightDevice*)dev;
    fz_matrix toDevice = fz_concat(ctm, ldev->deviceCtm);
    float expansion = fz_matrix_expansion(toDevice);

    fz_stroke_state* thin = nullptr;
    fz_path* snapped = nullptr;
    fz_var(thin);
    fz_var(snapped);
    fz_try(ctx) {
        thin = fz_clone_stroke_state(ctx, stroke);
        if (ldev->weight > 0) {
            // Blend one device pixel with the PDF width in path units. Keep
            // the original geometry, caps, joins and dash pattern.
            if (expansion >= FLT_EPSILON) {
                thin->linewidth = (1.f - ldev->weight) / expansion + ldev->weight * stroke->linewidth;
            }
            fz_stroke_path(ctx, dev->passthrough, path, thin, ctm, colorspace, color, alpha, color_params);
        } else {
            // Level 1 snaps to the pixel grid so a line fills one solid row.
            thin->linewidth = 1.f;
            // ends on pixel centers: a square cap reaches the pixel edge, a butt cap stops half a pixel short
            thin->start_cap = thin->end_cap = thin->dash_cap = FZ_LINECAP_SQUARE;
            // dashes were in the path's units, the path is now in pixels
            for (int i = 0; i < thin->dash_len; i++) {
                thin->dash_list[i] *= expansion;
            }
            thin->dash_phase *= expansion;
            fz_path_walker walker{};
            walker.moveto = hairline_moveto;
            walker.lineto = hairline_lineto;
            walker.curveto = hairline_curveto;
            walker.closepath = hairline_closepath;
            snapped = fz_new_path(ctx);
            HairlineSnap snap{snapped, toDevice};
            fz_walk_path(ctx, path, &walker, &snap);
            // the draw device applies deviceCtm: undo it so the snapped points stay put
            fz_stroke_path(ctx, dev->passthrough, snapped, thin, ldev->deviceInv, colorspace, color, alpha,
                           color_params);
        }
    }
    fz_always(ctx) {
        fz_drop_path(ctx, snapped);
        fz_drop_stroke_state(ctx, thin);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

// Levels 1-9 adjust stroke widths for display. Takes ownership of <inner>.
// <deviceCtm> is the draw device's fz_matrix (zoom, rotation) as 6 floats, which
// is not in the per-call CTM when running a display list with fz_identity.
// Floats because fz_matrix can't be forward-declared in PdfCad.h.
fz_device* PdfLineWeightWrapDevice(fz_context* ctx, fz_device* inner, const float* deviceCtm, int level) {
    auto* ldev = (LineWeightDevice*)fz_new_passthrough_device_of_size(ctx, inner, sizeof(LineWeightDevice));
    fz_drop_device(ctx, inner);
    const float* m = deviceCtm;
    ldev->weight = (level - 1) / 9.f;
    ldev->deviceCtm = fz_make_matrix(m[0], m[1], m[2], m[3], m[4], m[5]);
    ldev->deviceInv = fz_invert_matrix(ldev->deviceCtm);
    ldev->super.stroke_path = line_weight_stroke_path;
    return &ldev->super;
}

static unsigned char CadClampByte(float v) {
    if (v <= 0.f) {
        return 0;
    }
    if (v >= 255.f) {
        return 255;
    }
    return (unsigned char)lroundf(v);
}

// Post-process a rendered page bitmap for raster/screenshot CAD PDFs: darken
// mid-gray pixels toward Acrobat-like line contrast, leaving near-white
// background alone. Used instead of the wrap device for pages whose content
// is one big embedded image.
void PdfCadEnhancePixmap(fz_context* ctx, fz_pixmap* pix, float zoom, bool rasterDominant) {
    if (!pix || !rasterDominant) {
        return;
    }
    // the channels are read by position, so anything but RGB or BGR (e.g.
    // CMYK, which also passes an n >= 3 test) would be misinterpreted
    int ir = 0;
    int ib = 2;
    if (fz_colorspace_type(ctx, pix->colorspace) == FZ_COLORSPACE_BGR) {
        ir = 2;
        ib = 0;
    } else if (!fz_colorspace_is_rgb(ctx, pix->colorspace)) {
        return;
    }

    float expansion = zoom > 0.01f ? 1.f / zoom : 1.f;
    float blend = CadEnhanceBlendForExpansion(expansion);
    blend = std::max(blend, 0.55f);

    unsigned char* s = pix->samples;
    int n = pix->n;
    for (int y = 0; y < pix->h; y++) {
        for (int x = 0; x < pix->w; x++) {
            float fr = (float)s[ir] / 255.f;
            float fg = (float)s[1] / 255.f;
            float fb = (float)s[ib] / 255.f;
            if (fr > 0.96f && fg > 0.96f && fb > 0.96f) {
                s += n;
                continue;
            }

            float outR, outG, outB;
            CadAcrobatGrayRgb(fr, fg, fb, &outR, &outG, &outB);
            CadBlendRgb(fr, fg, fb, outR, outG, outB, blend, &outR, &outG, &outB);

            float lum = (0.2126f * outR) + (0.7152f * outG) + (0.0722f * outB);
            float maxC = std::max({outR, outG, outB});
            float minC = std::min({outR, outG, outB});
            if (lum > 0.40f && lum < 0.90f && maxC - minC < 0.15f) {
                float factor = 1.f - (0.28f * blend * (lum - 0.40f) / 0.50f);
                outR *= factor;
                outG *= factor;
                outB *= factor;
            }

            s[ir] = CadClampByte(outR * 255.f);
            s[1] = CadClampByte(outG * 255.f);
            s[ib] = CadClampByte(outB * 255.f);
            s += n;
        }
        s += pix->stride - ((size_t)pix->w * n);
    }
}

static float CadMinLineWidthForZoom(float zoom, bool hairlineDoc) {
    float z = std::max(zoom, 0.20f);
    // Device pixels. Hairline CAD needs a modest floor; avoid double-boosting with stroke rewrites.
    float minLw = hairlineDoc ? (0.50f + (0.55f / z)) : (0.14f + (0.38f / z));
    float maxLw = hairlineDoc ? 1.25f : 0.62f;
    return std::min(minLw, maxLw);
}

// RAII: raise the context's minimum rendered line width for the duration of a
// page render, so hairlines stay visible when zoomed out. Per-thread context
// state (Ctx() clones), so no locking needed.
CadMinLineWidthScope::CadMinLineWidthScope(fz_context* ctxIn, float zoom, bool activeIn, bool hairlineDoc) {
    if (!activeIn) {
        return;
    }
    ctx = ctxIn;
    saved = fz_graphics_min_line_width(ctx);
    fz_set_graphics_min_line_width(ctx, CadMinLineWidthForZoom(zoom, hairlineDoc));
}

CadMinLineWidthScope::~CadMinLineWidthScope() {
    if (ctx) {
        fz_set_graphics_min_line_width(ctx, saved);
    }
}
