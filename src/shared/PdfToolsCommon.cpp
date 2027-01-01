/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Dict.h"
#include "base/UITask.h"
#include "gui/Dpi.h"
#include "base/File.h"
#include "base/DirScan.h"
#ifndef SUMATRA_NG
#include "base/Win.h"
#endif
#include "gui/UIModels.h"
#include "gui/PlatformFont.h"
#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "base/Timer.h"
#include "EngineAll.h"
#include "Annotation.h"
#include "PdfCreator.h"
#include "AnnotationsExport.h"
#include "ImageReader.h"
#include "PngOptimizer.h"
#include "base/Pixmap.h"
#include "SumatraPDF.h"
#include "SumatraConfig.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Translations.h"
#include "Flags.h"
#include "DisplayModel.h"
#include "TextSelection.h"
#include "Selection.h"
#include "SearchAndDDECommon.h"
#include "Theme.h"
#include "Notifications.h"
#include "Toolbar.h"
#include "Commands.h"
#include "AppTools.h"
#include "Ocr.h"
#include "OcrCache.h"
#include "PdfTools.h"
#include "PdfToolsCommon.h"
#include "Cli.h"
#include "SumatraPDFCommon.h"
#include "ProgressUpdateUI.h"
#include "TextSearch.h"
#include "SearchAndDDE.h"
#include "FindBar.h"
#include "PdfContentEdit.h"
#include "ContentEditCommon.h"
#include "AnnotEditToolbar.h"
#include "AnnotFilterToolbar.h"

#include <mupdf/fitz.h>

Kind kNotifSaveSelectionAsImage = "notifSaveSelectionAsImage";

// Scanned headings often arrive in all caps. Keep punctuation and spacing
// intact and treat apostrophes within a word as part of it (#6832).
TempStr BookmarkNameCaseTemp(Str name, BookmarkCase mode) {
    static constexpr SeqStrings minorWords = "a\0an\0and\0as\0at\0but\0by\0for\0from\0in\0nor\0of\0on\0or\0the\0to\0";
    int lastLetter = len(name);
    while (lastLetter > 0 && !fz_isalpha(Utf8CodepointPrev(name, lastLetter))) {
    }
    str::Builder out;
    bool start = true;
    for (int i = 0; i < len(name);) {
        int begin = i;
        int c = Utf8CodepointNext(name, i);
        if (!fz_isalpha(c)) {
            out.Append(Str(name.s + begin, i - begin));
            if (c == '.' || c == '!' || c == '?' || c == ':') {
                start = true;
            }
            continue;
        }
        while (i < len(name)) {
            int next = i;
            c = Utf8CodepointNext(name, next);
            bool apostrophe =
                (c == '\'' || c == 0x2019) && next < len(name) && fz_isalpha(Utf8CodepointAtByte(name, next));
            if (!fz_isalpha(c) && !IsCombiningMark(c) && !apostrophe) {
                break;
            }
            i = next;
        }
        // In title case, lowercase common English connecting words except
        // at the start or end of the heading.
        Str word(name.s + begin, i - begin);
        bool upper = start || (mode == BookmarkCase::Title && (i > lastLetter || SeqStrIndexI(minorWords, word) < 0));
        for (int j = 0; j < len(word);) {
            c = Utf8CodepointNext(word, j);
            char bytes[4];
            int n = 0;
            str::Utf8Encode(bytes, n, upper ? fz_toupper(c) : fz_tolower(c));
            out.Append(Str(bytes, n));
            upper = false;
        }
        start = false;
    }
    return ToStrTemp(out);
}

// a usable page range: Delete Pages cannot take every page
// the value of -p for a tool re-opening srcPath, the current tab's file
char* PdfToolPasswordTemp(MainWindow* win, Str srcPath) {
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    return CStrTemp(EngineMupdfToolPasswordTemp(tab ? tab->GetEngine() : nullptr, srcPath));
}

// The file a tool that re-opens the PDF from disk reads: srcPath, or a temp copy
// with the unsaved annotations (*tmpPath, deleted by the caller). Empty if saving failed.
TempStr PdfToolInputTemp(EngineBase* engine, Str srcPath, TempStr* tmpPath) {
    *tmpPath = {};
    if (!engine || !EngineHasUnsavedAnnotations(engine)) {
        return str::DupTemp(srcPath);
    }
    TempStr path = GetTempFilePathTemp(StrL("pdftool"));
    if (len(path) == 0 || !EngineMupdfSaveCopy(engine, path)) {
        file::Delete(path);
        return {};
    }
    *tmpPath = path;
    return path;
}

bool PageRangeOk(Str s, int pageCount, bool isExtract, Vec<int>& pages) {
    if (!ParseDeletePages(s, pageCount, pages)) {
        return false;
    }
    return isExtract || len(pages) < pageCount;
}

// "4 of 7 pages" for the pages a range picks; "of 7 pages" while it is not usable
TempStr PageRangeCountTemp(Str s, int pageCount, bool isExtract) {
    Vec<int> pages;
    if (!PageRangeOk(s, pageCount, isExtract, pages)) {
        return fmt(Tr("of %d pages").s, pageCount);
    }
    return PageCountTextTemp(len(pages), pageCount);
}

TempStr PageCountTextTemp(int nPages, int pageCount) {
    return fmt(Tr("%d of %d pages").s, nPages, pageCount);
}

TempStr PageRangeHintTemp() {
    // Embed the example left-to-right, including its trailing hyphen. The
    // Windows renderers ignore LRI/PDI here, so use LRE/PDF (#6785).
    Str example = StrL("2, 5-7, 13-");
    if (IsUIRtl()) {
        example = str::JoinTemp(StrL("\u202A"), example, StrL("\u202C"));
    }
    return str::JoinTemp(Tr("Page range"), StrL(": "), example);
}

// "3,1-2,3,5-N" in the order given, including repeats. Dialogs can check
// the syntax and bounds without expanding every range on each keystroke.
static bool ParsePdfRange(Str s, int pageCount, Vec<int>* pages) {
    if (len(s) == 0) {
        return false;
    }
    StrVec parts;
    Split(&parts, s, StrL(","), true);
    if (len(parts) == 0) {
        return false;
    }
    for (int pi = 0; pi < len(parts); pi++) {
        Str part = parts[pi];
        str::TrimWSInPlace(part, str::TrimOpt::Both);
        if (len(part) == 0) {
            return false;
        }
        // check for range "A-B" where A/B can be a number or "N"
        Str startStr, endStr;
        if (str::CutChar(part, '-', &startStr, &endStr)) {
            str::TrimWSInPlace(startStr, str::TrimOpt::Both);
            str::TrimWSInPlace(endStr, str::TrimOpt::Both);
            if (len(startStr) == 0) {
                return false;
            }
            // "8-" means "8-N" (from page 8 to the last page)
            bool endIsEmpty = len(endStr) == 0;
            int start, end;
            if (str::EqI(startStr, StrL("N"))) {
                start = pageCount;
            } else {
                start = !str::IsNull(str::Parse(startStr, "%d%$", &start)) ? start : -1;
            }
            if (endIsEmpty || str::EqI(endStr, StrL("N"))) {
                end = pageCount;
            } else {
                end = !str::IsNull(str::Parse(endStr, "%d%$", &end)) ? end : -1;
            }
            if (start < 1 || start > pageCount || end < 1 || end > pageCount || start > end) {
                return false;
            }
            if (pages) {
                for (int i = start; i <= end; i++) {
                    VecAppend(*pages, i);
                }
            }
        } else {
            // single page
            int page;
            if (str::EqI(part, StrL("N"))) {
                page = pageCount;
            } else {
                page = !str::IsNull(str::Parse(part, "%d%$", &page)) ? page : -1;
            }
            if (page < 1 || page > pageCount) {
                return false;
            }
            if (pages) {
                VecAppend(*pages, page);
            }
        }
    }
    return true;
}

bool ParsePdfPageOrder(Str s, int pageCount, Vec<int>& pages) {
    return ParsePdfRange(s, pageCount, &pages);
}

// Return a sorted list of unique 1-based page numbers.
bool ParseDeletePages(Str s, int pageCount, Vec<int>& pagesToDelete) {
    if (!ParsePdfPageOrder(s, pageCount, pagesToDelete)) {
        return false;
    }
    // sort and deduplicate
    VecSort(pagesToDelete, [](const int* a, const int* b) -> int { return *a - *b; });
    int prev = -1;
    Vec<int> unique;
    for (int p : pagesToDelete) {
        if (p != prev) {
            VecAppend(unique, p);
            prev = p;
        }
    }
    pagesToDelete = unique;
    return true;
}

// Build the page range string of pages to KEEP (complement of pagesToDelete).
TempStr BuildKeepPagesRangeTemp(int pageCount, const Vec<int>& pagesToDelete) {
    str::Builder s;
    int delIdx = 0;
    int rangeStart = -1;
    int rangeEnd = -1;
    for (int p = 1; p <= pageCount; p++) {
        bool shouldDelete = (delIdx < len(pagesToDelete) && pagesToDelete[delIdx] == p);
        if (shouldDelete) {
            delIdx++;
            if (rangeStart != -1) {
                if (len(s) > 0) {
                    s.AppendChar(',');
                }
                if (rangeStart == rangeEnd) {
                    s.Append(fmt("%d", rangeStart));
                } else {
                    s.Append(fmt("%d-%d", rangeStart, rangeEnd));
                }
                rangeStart = -1;
            }
        } else {
            if (rangeStart == -1) {
                rangeStart = p;
            }
            rangeEnd = p;
        }
    }
    if (rangeStart != -1) {
        if (len(s) > 0) {
            s.AppendChar(',');
        }
        if (rangeStart == rangeEnd) {
            s.Append(fmt("%d", rangeStart));
        } else {
            s.Append(fmt("%d-%d", rangeStart, rangeEnd));
        }
    }
    return ToStrTemp(s);
}

// Format a sorted list of page numbers as a compact range string (e.g. "1-3,5,7-10").
TempStr FormatPageRangeTemp(const Vec<int>& pages) {
    str::Builder s;
    int i = 0;
    int n = len(pages);
    while (i < n) {
        int start = pages[i];
        int end = start;
        while (i + 1 < n && pages[i + 1] == end + 1) {
            end = pages[++i];
        }
        if (len(s) > 0) {
            s.AppendChar(',');
        }
        if (start == end) {
            s.Append(fmt("%d", start));
        } else {
            s.Append(fmt("%d-%d", start, end));
        }
        i++;
    }
    return ToStrTemp(s);
}

bool KeepOnlyPagesWithAnnotations(EngineBase* engine, Vec<int>& pages) {
    Vec<Annotation*> annotations;
    if (!EngineGetAnnotations(engine, annotations)) {
        return false;
    }

    Vec<int> annotationPages;
    VecReserve(annotationPages, len(annotations));
    for (Annotation* annotation : annotations) {
        VecAppend(annotationPages, PageNo(annotation));
    }
    std::sort(annotationPages.begin(), annotationPages.end());

    Vec<int> filteredPages;
    for (int pageNo : pages) {
        if (std::binary_search(annotationPages.begin(), annotationPages.end(), pageNo)) {
            VecAppend(filteredPages, pageNo);
        }
    }
    pages = filteredPages;
    return true;
}

void ShowPdfDeletePageDialog(MainWindow* win) {
    ShowPdfPageRangeDialog(win, false);
}

void ShowPdfExtractPagesDialog(MainWindow* win) {
    ShowPdfPageRangeDialog(win, true);
}

// Default destination: same path with .pdf extension, made unique if the file
// already exists (e.g. comic.cbz → comic.pdf, or comic.1.pdf if taken).
TempStr DefaultPdfDestPathTemp(Str srcPath) {
    if (len(srcPath) == 0) {
        return {};
    }
    TempStr noExt = path::GetPathNoExtTemp(srcPath);
    if (len(noExt) == 0) {
        noExt = str::DupTemp(srcPath);
    }
    TempStr pdfPath = str::JoinTemp(noExt, StrL(".pdf"));
    return MakeUniqueFilePathTemp(pdfPath);
}

// Extract Pages from XPS, EPUB, ... (IsMupdfNonPdfDoc): the pages of the open
// document as laid out, written to a new PDF (#6509)
bool ExtractPagesToNewPdf(WindowTab* tab, const Vec<int>& pages, Str destPath) {
    if (!IsMupdfNonPdfDoc(tab)) {
        return false;
    }
    // the destination folder may not exist yet (issue #6424)
    dir::CreateForFile(destPath);
    logf("ExtractPagesToNewPdf: %d pages from '%s' to '%s'\n", len(pages), tab->filePath, destPath);
    return EngineMupdfExtractPagesToPdf(tab->GetEngine(), pages, destPath);
}

// Same conversion as File → Convert to PDF (issue #4118).
// a stamp like tmpl on each page, its text format with {n} the page's number,
// counting from start on the first page, and {total} the last number
void PageStamps(const Vec<int>& pages, const PdfStamp& tmpl, Str format, int start, Vec<PdfStamp>& out) {
    int total = start + len(pages) - 1;
    for (int i = 0; i < len(pages); i++) {
        TempStr text = str::ReplaceTemp(format, StrL("{n}"), fmt("%d", start + i));
        text = str::ReplaceTemp(text, StrL("{total}"), fmt("%d", total));
        PdfStamp st = tmpl;
        st.pageNo = pages[i];
        st.text = text;
        VecAppend(out, st);
    }
}

// the Position drop-down's choices, in its order
static const PdfStampPos kPageNumberPositions[] = {
    PdfStampPos::BottomCenter, PdfStampPos::BottomRight, PdfStampPos::BottomLeft,
    PdfStampPos::TopCenter,    PdfStampPos::TopRight,    PdfStampPos::TopLeft,
};

void PageNumberPositionLabels(StrVec& out) {
    for (Str label : {Tr("Bottom center"), Tr("Bottom right"), Tr("Bottom left"), Tr("Top center"), Tr("Top right"),
                      Tr("Top left")}) {
        out.Append(label);
    }
}

void PdfSizeLines(const PdfSizeBreakdown& sizes, StrVec& lines) {
    if (!sizes.total) {
        lines.Append(Tr("Size breakdown unavailable"));
        return;
    }
    lines.Append(fmt("%s   %s", Tr("Original file"), FormatFileSizeTransTemp(sizes.total)));
    auto line = [&](Str label, i64 bytes) {
        TempStr s = fmt("%s   %s   (%.1f%%)", label, FormatFileSizeShortTransTemp(bytes), 100.0 * bytes / sizes.total);
        lines.Append(RtlPercentagesTemp(s));
    };
    line(Tr("Images"), sizes.images);
    line(Tr("Embedded fonts"), sizes.fonts);
    line(Tr("Page content"), sizes.content);
    line(Tr("Attachments"), sizes.attachments);
    line(Tr("Other data"), sizes.other);
}

void PdfCompressQualityLabels(StrVec& out) {
    for (Str label : {Tr("Same quality"), Tr("Balanced (150 dpi pictures)"), Tr("Smallest (75 dpi pictures)")}) {
        out.Append(label);
    }
}

bool PdfCompressQualityFromName(Str name, PdfCompressQuality& out) {
    if (str::EqI(name, StrL("same"))) {
        out = PdfCompressQuality::Same;
    } else if (str::EqI(name, StrL("balanced"))) {
        out = PdfCompressQuality::Balanced;
    } else if (str::EqI(name, StrL("smallest"))) {
        out = PdfCompressQuality::Smallest;
    } else {
        return false;
    }
    return true;
}

// mutool clean's options for Compress PDF. Color and gray pictures above 1.5x
// the target dpi are scaled down to it and saved as JPEG, kept as they were
// when that isn't smaller. Black and white scans are left alone.
void AppendPdfCompressArgs(Vec<char*>& argv, PdfCompressQuality quality) {
    // -z also compresses the page content streams regenerated by image rewriting (#6738).
    static const char* lossless[] = {"-gggg", "-e", "100", "-z", "-f", "-i", "-t", "-Z"};
    for (const char* a : lossless) {
        VecAppend(argv, (char*)a);
    }
    // the subsample options take threshold,target dpi
    static const char* balanced[] = {"--color-image-subsample-dpi=225,150", "--gray-image-subsample-dpi=225,150",
                                     "--color-image-recompress-method=jpeg:75",
                                     "--gray-image-recompress-method=jpeg:75"};
    static const char* smallest[] = {"--color-image-subsample-dpi=112,75", "--gray-image-subsample-dpi=112,75",
                                     "--color-image-recompress-method=jpeg:60",
                                     "--gray-image-recompress-method=jpeg:60"};
    if (quality == PdfCompressQuality::Same) {
        return;
    }
    // average only halves, so 300 dpi stays 300 for a 150 target
    static const char* bicubic[] = {"--color-image-subsample-method=bicubic", "--gray-image-subsample-method=bicubic"};
    for (const char* a : bicubic) {
        VecAppend(argv, (char*)a);
    }
    const char** extra = quality == PdfCompressQuality::Balanced ? balanced : smallest;
    for (int i = 0; i < dimofi(balanced); i++) {
        VecAppend(argv, (char*)extra[i]);
    }
}

// what Add Watermark (gray, see-through, across the middle) and Add Page
// Numbers (at positionIdx, numbered from 1) put on the pages
void DialogStamps(bool watermark, Str text, const Vec<int>& pages, int positionIdx, Vec<PdfStamp>& out) {
    PdfStamp tmpl;
    if (watermark) {
        tmpl.pos = PdfStampPos::Diagonal;
        tmpl.r = tmpl.g = tmpl.b = kWatermarkGray;
        tmpl.opacity = kWatermarkOpacity;
    } else {
        tmpl.pos = kPageNumberPositions[std::clamp(positionIdx, 0, (int)dimofi(kPageNumberPositions) - 1)];
        tmpl.size = kPageNumberSize;
        tmpl.margin = kPageNumberMargin;
    }
    PageStamps(pages, tmpl, text, 1, out);
}

// a copy of the document (with its unsaved annotations) with the stamps on,
// saved as destPath; the document shown stays as it is
bool StampPdfToFile(EngineBase* engine, const Vec<PdfStamp>& stamps, Str destPath, Str* errOut) {
    EngineBase* copy = engine ? engine->Clone() : nullptr;
    if (!copy) {
        *errOut = StrL("couldn't open a copy of the document");
        return false;
    }
    bool ok = EngineMupdfStampText(copy, stamps, errOut);
    if (ok) {
        dir::CreateForFile(destPath);
        ok = EngineMupdfSaveCopy(copy, destPath);
        if (!ok) {
            *errOut = fmt("couldn't write '%s'", destPath);
        }
    }
    SafeEngineRelease(&copy);
    return ok;
}

bool ConvertImageCollectionToPdf(EngineBase* engine, Str destPath) {
    if (!engine || !engine->isImageCollection || len(destPath) == 0) {
        return false;
    }

    TempStr producer = fmt("SumatraPDF %s", currentVersion);
    PdfCreator::SetProducerName(producer);
    return PdfCreator::SaveImageCollectionAsPdf(destPath, engine);
}

// OFD keeps its text and vector paths; image collections become one image per page
static bool ConvertDocToPdf(EngineBase* engine, Str destPath) {
    if (EngineMupdfIsOfd(engine)) {
        return EngineMupdfSaveAsPdf(engine, destPath);
    }
    return ConvertImageCollectionToPdf(engine, destPath);
}

// Make PDF From Images: the Open dialog's filter, "\1" separated as ng's
Str ImagesToPdfFilter() {
    return StrL(
        "Images\1*.png;*.jpg;*.jpeg;*.gif;*.bmp;*.tif;*.tiff;*.webp;*.heic;*.heif;*.avif;*.jp2;*.jxl\1"
        "All files\1*.*\1");
}

// next to the first image, named after it: scan1.jpg -> scan1.pdf
TempStr ImagesToPdfDestTemp(Str firstImage) {
    return MakeUniqueFilePathTemp(str::JoinTemp(path::GetPathNoExtTemp(firstImage), StrL(".pdf")));
}

// Writes a PDF with a page per image to dest. Empty when it worked, else what
// to tell the user.
TempStr MakePdfFromImagesTemp(const StrVec& paths, Str dest) {
    TempStr producer = fmt("SumatraPDF %s", currentVersion);
    PdfCreator::SetProducerName(producer);
    int bad = 0;
    ImagesPdfResult res = PdfCreator::SaveImagesAsPdf(paths, dest, &bad);
    if (res == ImagesPdfResult::BadImage) {
        return fmt(Tr("Couldn't load image '%s'").s, path::GetBaseNameTemp(paths[bad]));
    }
    if (res == ImagesPdfResult::WriteFailed) {
        return fmt(Tr("Couldn't save '%s'").s, dest);
    }
    return {};
}

// Export Annotations: next to the document, foo.pdf -> foo-annotations.md
TempStr AnnotationsExportDestTemp(Str docPath) {
    TempStr base = str::JoinTemp(path::GetPathNoExtTemp(docPath), StrL("-annotations.md"));
    return MakeUniqueFilePathTemp(base);
}

// Writes the document's annotations (unsaved ones too) to dest: CSV for a .csv
// file, else Markdown. Empty when it worked, else what to tell the user.
TempStr ExportAnnotationsTemp(WindowTab* tab, Str dest) {
    Str docPath = tab->filePath;
    auto* engine = tab->GetEngine();
    if (path::IsSame(docPath, dest) || str::EqI(docPath, dest)) return str::DupTemp(Tr("Choose another output file."));
    Vec<int> pages;
    for (int i = 1; i <= engine->PageCount(); i++) {
        VecAppend(pages, i);
    }
    Vec<AnnotRow> rows;
    CollectAnnotRows(engine, pages, rows);
    OrderReviewRows(rows, tab->reviewSort, tab->reviewDescending, tab->reviewFilter);
    if (str::EndsWithI(dest, StrL(".pdf"))) {
        TempStr html = AnnotationReportHtmlTemp(rows, path::GetBaseNameTemp(docPath));
        if (!SaveHtmlReportPdf(html, dest)) return fmt(Tr("Couldn't save '%s'").s, dest);
        return {};
    }
    bool csv = str::EndsWithI(dest, StrL(".csv"));
    TempStr data = csv ? AnnotationsCsvTemp(rows) : AnnotationsMarkdownTemp(rows, path::GetBaseNameTemp(docPath));
    if (!file::WriteFile(dest, data)) {
        return fmt(Tr("Couldn't save '%s'").s, dest);
    }
    return {};
}

// 0 if not a usable font size
int EbookPdfFontSizeFromText(Str s) {
    str::TrimWsBoth(s);
    int n = ParseInt(s);
    if (n < 1 || n > kEbookPdfMaxFontSize) {
        return 0;
    }
    return n;
}

// why caj2pdf failed for this file, {} if it didn't
TempStr CajErrorReasonTemp(Str path) {
    u32 code = 0;
    switch (GetCajError(path, &code)) {
        case CajError::None:
            return {};
        case CajError::NoConverter:
            return str::DupTemp(Tr("Opening CAJ files needs the caj2pdf converter"));
        case CajError::DownloadFailed:
            return str::DupTemp(Tr("Downloading the caj2pdf converter failed"));
        case CajError::ConverterDidNotRun:
            return fmt(Tr("The caj2pdf converter failed to run (error 0x%x)").s, code);
        case CajError::ConversionFailed:
            return fmt(Tr("The caj2pdf converter couldn't convert this file (exit code %d)").s, (int)code);
        case CajError::TimedOut:
            return str::DupTemp(Tr("The caj2pdf converter took too long"));
    }
    return {};
}

// Convert EPUB to PDF on the current document without its dialog. Used by
// tests/convert-epub-to-pdf.ts
TempStr ConvertEpubToPdfResultTemp(Str destPath, int pageSizeIdx, int fontSize, int* exitCodeOut) {
    auto finish = [&](int code, TempStr s) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return s;
    };
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    if (!IsEpubDoc(tab)) {
        return finish(2, str::DupTemp(StrL("NOTREADY no-epub")));
    }
    if (pageSizeIdx < 0 || pageSizeIdx >= dimofi(kEbookPdfPageSizes) || fontSize < 1) {
        return finish(1, str::DupTemp(StrL("ERROR bad-args")));
    }
    const EbookPdfPageSize& ps = kEbookPdfPageSizes[pageSizeIdx];
    int n = EngineMupdfEbookToPdf(tab->filePath, destPath, ps.dx, ps.dy, (float)fontSize);
    if (n == 0) {
        return finish(1, str::DupTemp(StrL("ERROR convert-failed")));
    }
    return finish(0, fmt("OK pages=%d", n));
}

TempStr ConvertImageCollectionToPdfResultTemp(Str srcPath, Str destPath, int* exitCodeOut) {
    auto finish = [&](int code, TempStr s) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return s;
    };
    if (len(srcPath) == 0 || len(destPath) == 0) {
        return finish(1, str::DupTemp(StrL("ERROR bad-args")));
    }
    EngineBase* engine = CreateEngineFromFile(srcPath, nullptr, false);
    if (!engine) {
        return finish(1, str::DupTemp(StrL("ERROR engine-create-failed")));
    }
    // as the Convert to PDF dialog
    bool ok = ConvertDocToPdf(engine, destPath);
    SafeEngineRelease(&engine);
    if (!ok) {
        return finish(1, str::DupTemp(StrL("ERROR convert-failed")));
    }
    return finish(0, str::DupTemp(StrL("OK")));
}

TempStr ExtractPdfPagesResultTemp(Str destPath, Str pagesSpec, int annotsOnly, int* exitCodeOut) {
    auto finish = [&](int code, TempStr s) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return s;
    };
    if (len(gWindows) == 0) {
        return finish(2, str::DupTemp(StrL("NOTREADY no-window")));
    }
    MainWindow* win = gWindows[0];
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    EngineBase* engine = tab ? tab->GetEngine() : nullptr;
    if (!engine || len(tab->filePath) == 0) {
        return finish(2, str::DupTemp(StrL("NOTREADY no-engine")));
    }
    if (len(destPath) == 0 || len(pagesSpec) == 0) {
        return finish(1, str::DupTemp(StrL("ERROR bad-args")));
    }
    int pageCount = engine->PageCount();
    Vec<int> parsedPages;
    if (!ParseDeletePages(pagesSpec, pageCount, parsedPages)) {
        return finish(1, str::DupTemp(StrL("ERROR bad-pages")));
    }
    if (IsMupdfNonPdfDoc(tab)) {
        if (!ExtractPagesToNewPdf(tab, parsedPages, destPath)) {
            return finish(1, str::DupTemp(StrL("ERROR extract")));
        }
        return finish(0, str::DupTemp(StrL("OK")));
    }
    if (annotsOnly) {
        if (!KeepOnlyPagesWithAnnotations(engine, parsedPages)) {
            return finish(1, str::DupTemp(StrL("ERROR annots")));
        }
        if (len(parsedPages) == 0) {
            return finish(1, str::DupTemp(StrL("ERROR no-annot-pages")));
        }
    }
    TempStr pageRange = FormatPageRangeTemp(parsedPages);
    Str inputPath = tab->filePath;
    TempStr tmpPath;
    if (EngineHasUnsavedAnnotations(engine)) {
        tmpPath = GetTempFilePathTemp(StrL("extract-pages"));
        if (len(tmpPath) == 0 || !EngineMupdfSaveCopy(engine, tmpPath)) {
            return finish(1, str::DupTemp(StrL("ERROR save-copy")));
        }
        inputPath = tmpPath;
    }
    dir::CreateForFile(destPath);
    char* argv[] = {
        (char*)"clean",     (char*)"-p",         CStrTemp(EngineMupdfToolPasswordTemp(engine, tab->filePath)),
        (char*)"-gggg",     (char*)"-e",         (char*)"100",
        (char*)"-f",        (char*)"-i",         (char*)"-t",
        (char*)"-Z",        CStrTemp(inputPath), CStrTemp(destPath),
        CStrTemp(pageRange)};
    int res = RunPdfToolMain(pdfclean_main, dimofi(argv), argv);
    if (tmpPath) {
        file::Delete(tmpPath);
    }
    if (res != 0) {
        return finish(1, str::DupTemp(StrL("ERROR pdfclean")));
    }
    return finish(0, str::DupTemp(StrL("OK")));
}

constexpr i64 kMaxSaveSelectionPixels = 100LL * 1000 * 1000;

constexpr int kMaxSaveSelectionSide = 16384;

float SaveSelectionZoom(EngineBase* engine, float dpi) {
    float fileDpi = engine->fileDPI;
    if (fileDpi <= 0) {
        fileDpi = 72.0f;
    }
    if (dpi < 1) {
        dpi = (float)kSaveSelectionDefaultDpi;
    }
    return dpi / fileDpi;
}

bool SaveSelectionSizeOk(int w, int h) {
    if (w <= 0 || h <= 0) {
        return false;
    }
    if (w > kMaxSaveSelectionSide || h > kMaxSaveSelectionSide) {
        return false;
    }
    i64 pixels = (i64)w * (i64)h;
    return pixels <= kMaxSaveSelectionPixels;
}

bool EstimateSelectionPx(RectF rect, float zoom, int& w, int& h) {
    w = (int)floorf((rect.dx * zoom) + 0.5f);
    h = (int)floorf((rect.dy * zoom) + 0.5f);
    return w > 0 && h > 0;
}

const ConvertImageFormat kConvertImageFormats[kConvertImageFormatCount] = {
    {StrL("PNG"), StrL(".png")},
    {StrL("JPEG"), StrL(".jpg")},
    {StrL("BMP"), StrL(".bmp")},
    {StrL("GIF"), StrL(".gif")},
};
constexpr int kConvertImageJpegIdx = 1;

// index into kConvertImageFormats for path's extension, -1 if none
static int FindConvertImageFormat(Str path) {
    if (str::EndsWithI(path, StrL(".jpeg"))) {
        return kConvertImageJpegIdx;
    }
    for (int i = 0; i < kConvertImageFormatCount; i++) {
        if (str::EndsWithI(path, kConvertImageFormats[i].ext)) {
            return i;
        }
    }
    return -1;
}

// index into kConvertImageFormats for path, PNG when the extension is unknown
int ConvertImageFormatIdxFromPath(Str path) {
    int idx = FindConvertImageFormat(path);
    return idx < 0 ? 0 : idx;
}

bool IsSupportedConvertImageExt(Str path) {
    return FindConvertImageFormat(path) >= 0;
}

bool PathHasPagePlaceholder(Str path) {
    return str::ContainsI(path, StrL("<N>"));
}

// dest template: if <N> is missing and we'll write more than one file, insert
// it before the extension so pages don't overwrite each other
TempStr EnsurePagePlaceholderTemp(Str path, bool multiPage) {
    if (PathHasPagePlaceholder(path) || !multiPage) {
        return str::DupTemp(path);
    }
    TempStr ext = path::GetExtTemp(path);
    TempStr noExt = path::GetPathNoExtTemp(path);
    if (len(ext) == 0) {
        return str::JoinTemp(noExt, StrL("-<N>.png"));
    }
    return str::JoinTemp(noExt, StrL("-<N>"), ext);
}

TempStr WithDefaultImageExtTemp(Str path) {
    if (IsSupportedConvertImageExt(path)) {
        return str::DupTemp(path);
    }
    TempStr ext = path::GetExtTemp(path);
    if (ext) {
        // has an extension we don't write
        return {};
    }
    return str::JoinTemp(path, StrL(".png"));
}

static TempStr ReplacePagePlaceholderTemp(Str path, int pageNo) {
    TempStr n = fmt("%d", pageNo);
    TempStr s = str::ReplaceTemp(path, StrL("<N>"), n);
    if (str::Contains(s, StrL("<n>"))) {
        s = str::ReplaceTemp(s, StrL("<n>"), n);
    }
    return s;
}

// the template ConvertPagesToImages writes: with an image extension and, for
// more than one page, <N>
static TempStr ImagesTemplateTemp(Str templatePath, int nPages) {
    TempStr withExt = WithDefaultImageExtTemp(templatePath);
    if (len(withExt) == 0) {
        return {};
    }
    return EnsurePagePlaceholderTemp(withExt, nPages > 1);
}

// how many of the files converting pages to templatePath writes already exist
int CountExistingImages(Str templatePath, const Vec<int>& pages) {
    TempStr templ = ImagesTemplateTemp(templatePath, len(pages));
    if (len(templ) == 0) {
        return 0;
    }
    int n = 0;
    for (int pageNo : pages) {
        if (file::Exists(ReplacePagePlaceholderTemp(templ, pageNo))) {
            n++;
        }
    }
    return n;
}

// templatePath with ".<k>" before the extension, the smallest k that
// overwrites none of the files: book-<N>.png => book-<N>.1.png (#6439)
TempStr UniqueImagesTemplateTemp(Str templatePath, const Vec<int>& pages) {
    if (CountExistingImages(templatePath, pages) == 0) {
        return str::DupTemp(templatePath);
    }
    TempStr templ = ImagesTemplateTemp(templatePath, len(pages));
    TempStr noExt = path::GetPathNoExtTemp(templ);
    TempStr ext = path::GetExtTemp(templ);
    for (int k = 1; k < 10000; k++) {
        TempStr candidate = fmt("%s.%d%s", noExt, k, ext);
        if (CountExistingImages(candidate, pages) == 0) {
            return candidate;
        }
    }
    return str::DupTemp(templatePath);
}

TempStr ExistingImagesTextTemp(int nExisting) {
    if (nExisting == 1) {
        return str::DupTemp(Tr("1 file already exists"));
    }
    return fmt(Tr("%d files already exist").s, nExisting);
}

static bool PageFitsDpi(EngineBase* engine, int pageNo, int dpi) {
    float zoom = SaveSelectionZoom(engine, (float)dpi);
    int w = 0;
    int h = 0;
    EstimateSelectionPx(engine->PageMediabox(pageNo), zoom, w, h);
    return SaveSelectionSizeOk(w, h);
}

bool PagesFitDpi(EngineBase* engine, const Vec<int>& pages, int dpi) {
    for (int pageNo : pages) {
        if (!PageFitsDpi(engine, pageNo, dpi)) {
            return false;
        }
    }
    return true;
}

// render each page at dpi and write it to templatePath with <N> replaced by
// the 1-based page number. Returns how many files were written.
int ConvertPagesToImages(EngineBase* engine, int rotation, Str templatePath, const Vec<int>& pages, int dpi,
                         Str* firstPathOwnedOut, const Func1<int>& onProgress) {
    if (firstPathOwnedOut) {
        *firstPathOwnedOut = {};
    }
    if (!engine || len(pages) == 0 || len(templatePath) == 0) {
        return 0;
    }
    TempStr withExt = WithDefaultImageExtTemp(templatePath);
    if (len(withExt) == 0) {
        return 0;
    }
    TempStr templ = EnsurePagePlaceholderTemp(withExt, len(pages) > 1);
    float zoom = SaveSelectionZoom(engine, (float)dpi);
    int nOk = 0;
    StrVec pngs;
    int nDone = 0;
    for (int pageNo : pages) {
        onProgress.Call(nDone++);
        if (!PageFitsDpi(engine, pageNo, dpi)) {
            logf("ConvertPagesToImages: page %d at %d DPI is too large\n", pageNo, dpi);
            continue;
        }
        TempStr dest = ReplacePagePlaceholderTemp(templ, pageNo);
        RenderPageArgs args(pageNo, zoom, rotation);
        Pixmap* px = engine->RenderPage(args);
        if (!px) {
            logf("ConvertPagesToImages: RenderPage failed for page %d\n", pageNo);
            continue;
        }
        px->xres = (float)dpi;
        px->yres = (float)dpi;
        // the destination folder may not exist yet (issue #6424)
        dir::CreateForFile(dest);
        bool ok = SavePixmapAsImageFile(px, dest);
        FreePixmap(px);
        if (!ok) {
            logf("ConvertPagesToImages: save failed for '%s'\n", dest);
            continue;
        }
        if (nOk == 0 && firstPathOwnedOut) {
            *firstPathOwnedOut = str::Dup(dest);
        }
        if (str::EndsWithI(dest, StrL(".png"))) {
            pngs.Append(dest);
        }
        nOk++;
    }
    OptimizePngFilesAsync(pngs);
    return nOk;
}

void CollectAllPages(int pageCount, Vec<int>& pages) {
    VecReset(pages);
    for (int i = 1; i <= pageCount; i++) {
        VecAppend(pages, i);
    }
}

TempStr ConvertPagesToImagesResultTemp(Str templatePath, Str pagesSpec, int dpi, int* exitCodeOut) {
    auto finish = [&](int code, TempStr s) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return s;
    };
    if (len(gWindows) == 0) {
        return finish(2, str::DupTemp(StrL("NOTREADY no-window")));
    }
    MainWindow* win = gWindows[0];
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (!engine) {
        return finish(2, str::DupTemp(StrL("NOTREADY no-engine")));
    }
    int pageCount = engine->PageCount();
    Vec<int> pages;
    if (str::EqI(pagesSpec, StrL("current"))) {
        int cur = dm->CurrentPageNo();
        if (cur < 1 || cur > pageCount) {
            return finish(1, str::DupTemp(StrL("ERROR bad-current")));
        }
        VecAppend(pages, cur);
    } else if (str::EqI(pagesSpec, StrL("all"))) {
        CollectAllPages(pageCount, pages);
    } else if (!ParseDeletePages(pagesSpec, pageCount, pages)) {
        return finish(1, str::DupTemp(StrL("ERROR bad-pages")));
    }
    if (dpi < 1) {
        dpi = kConvertPdfToImagesDpi;
    }
    Str firstPath;
    int n = ConvertPagesToImages(engine, dm->GetRotation(), templatePath, pages, dpi, &firstPath);
    if (n == 0) {
        str::Free(firstPath);
        return finish(1, str::DupTemp(StrL("ERROR convert-failed")));
    }
    TempStr res = fmt("OK n=%d first=%s", n, firstPath);
    str::Free(firstPath);
    return finish(0, res);
}

Pixmap* RenderSelectionPixmap(EngineBase* engine, int rotation, int pageNo, RectF rect, float dpi) {
    if (!engine || rect.IsEmpty()) {
        return nullptr;
    }
    if (pageNo < 1 || pageNo > engine->PageCount()) {
        return nullptr;
    }
    float zoom = SaveSelectionZoom(engine, dpi);
    int estW = 0;
    int estH = 0;
    if (!EstimateSelectionPx(rect, zoom, estW, estH) || !SaveSelectionSizeOk(estW, estH)) {
        logf("RenderSelectionPixmap: %dx%d at %.0f DPI is too large\n", estW, estH, dpi);
        return nullptr;
    }
    RenderPageArgs args(pageNo, zoom, rotation, &rect, RenderTarget::Export);
    Pixmap* px = engine->RenderPage(args);
    if (!px) {
        logf("RenderSelectionPixmap: RenderPage failed page %d\n", pageNo);
        return nullptr;
    }
    px->xres = dpi;
    px->yres = dpi;
    return PixmapToBgra(px);
}

bool WriteSelectionPixmap(Pixmap* px, Str destPath) {
    if (!px || len(destPath) == 0) {
        return false;
    }
    // the destination folder may not exist yet (issue #6424)
    dir::CreateForFile(destPath);
    bool ok = false;
    if (str::EndsWithI(destPath, StrL(".png"))) {
        // lodepng (no pHYs, so EngineImages displays 1:1) now, zopfli in the
        // background: a 300 dpi page takes it many seconds
        Str png = EncodePngFromPixmap(px);
        ok = len(png) > 0 && file::WriteFile(destPath, png);
        str::Free(png);
        if (!ok) {
            file::Delete(destPath);
        } else {
            OptimizePngFileAsync(destPath);
        }
    } else {
        ok = SavePixmapAsImageFile(px, destPath);
    }
    return ok;
}

static bool SavePageRectAsImage(EngineBase* engine, int rotation, int pageNo, RectF rect, Str destPath, float dpi,
                                int* widthOut, int* heightOut) {
    if (widthOut) {
        *widthOut = 0;
    }
    if (heightOut) {
        *heightOut = 0;
    }
    Pixmap* px = RenderSelectionPixmap(engine, rotation, pageNo, rect, dpi);
    if (!px) {
        return false;
    }
    bool ok = WriteSelectionPixmap(px, destPath);
    if (ok) {
        if (widthOut) {
            *widthOut = px->width;
        }
        if (heightOut) {
            *heightOut = px->height;
        }
    }
    FreePixmap(px);
    return ok;
}

TempStr SaveSelectionAsImageResultTemp(Str destPath, int dpi, int pageNo, int x, int y, int dx, int dy,
                                       int* exitCodeOut) {
    auto finish = [&](int code, TempStr s) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return s;
    };
    if (len(gWindows) == 0) {
        return finish(2, str::DupTemp(StrL("NOTREADY no-window")));
    }
    MainWindow* win = gWindows[0];
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (!engine) {
        return finish(2, str::DupTemp(StrL("NOTREADY no-engine")));
    }
    if (len(destPath) == 0 || dpi < 1 || dx <= 0 || dy <= 0) {
        return finish(1, str::DupTemp(StrL("ERROR bad-args")));
    }
    TempStr withExt = WithDefaultImageExtTemp(destPath);
    if (len(withExt) == 0) {
        return finish(1, str::DupTemp(StrL("ERROR bad-ext")));
    }
    RectF rect{(float)x, (float)y, (float)dx, (float)dy};
    int w = 0;
    int h = 0;
    if (!SavePageRectAsImage(engine, dm->PageRotation(pageNo), pageNo, rect, withExt, (float)dpi, &w, &h)) {
        return finish(1, str::DupTemp(StrL("ERROR save-failed")));
    }
    return finish(0, fmt("OK w=%d h=%d path=%s", w, h, withExt));
}

bool ExtractTextViaEngine(WindowTab* tab, Str destPath, Str pages) {
    DisplayModel* dm = tab ? tab->AsFixed() : nullptr;
    if (!dm || path::IsSame(tab->filePath, destPath)) {
        return false;
    }
    EngineBase* engine = dm->GetEngine();
    if (!engine) {
        return false;
    }
    int pageCount = engine->PageCount();
    Vec<PageRange> ranges;
    if (!ParsePageRanges(pages, ranges)) {
        return false;
    }
    str::Builder text;
    for (auto& range : ranges) {
        int start = std::max(range.start, 1);
        int end = std::min(range.end, pageCount);
        for (int pageNo = start; pageNo <= end; pageNo++) {
            if (engine->isImageCollection) {
                Str recognized = engine->GetTextForPage(pageNo);
                if (len(recognized)) {
                    text.Append(recognized);
                    text.AppendChar('\n');
                }
                continue;
            }
            PageText pt = engine->ExtractPageText(pageNo);
            if (pt.text) {
                text.Append(Str(pt.text.s));
                text.AppendChar('\n');
            }
            FreePageText(&pt);
        }
    }
    return file::WriteFile(destPath, ToStr(text));
}

static AtomicInt gSaveSelImgRunning = 0;

static void SaveSelImgThread(SaveSelImgWork* d) {
    d->ok = WriteSelectionPixmap(d->px, d->destPath);
    FreePixmap(d->px);
    d->px = nullptr;
    uitask::Post(MkFunc0(FinishSaveSelImg, d), "FinishSaveSelImg");
    AtomicIntDec(&gSaveSelImgRunning);
    AtomicIntDec(&gDangerousThreadCount);
}

void StartSaveSelImg(SaveSelImgWork* d) {
    AtomicIntInc(&gSaveSelImgRunning);
    AtomicIntInc(&gDangerousThreadCount);
    RunAsync(MkFunc0(SaveSelImgThread, d), StrL("SaveSelImg"));
}

// Quitting right after Save must not cut the image short. The limit is for a
// destination that stopped responding.
void WaitForSaveSelImg() {
    constexpr int kMaxWaitMs = 30 * 1000;
    TimeStamp start = TimeGet();
    while (AtomicIntGet(&gSaveSelImgRunning) > 0) {
        if (TimeSinceInMs(start) > kMaxWaitMs) {
            log(StrL("WaitForSaveSelImg: timed out\n"));
            return;
        }
        SleepInMs(10);
    }
}

// the tools keep getopt state in globals: one runs at a time
static Mutex gPdfToolMutex;

int RunPdfToolMain(PdfToolMain toolMain, int argc, char** argv) {
    ScopedMutex lock(&gPdfToolMutex);
    fz_set_optind(0);
    return toolMain(argc, argv);
}

PdfToolJob* NewPdfToolJob(PdfToolMain toolMain, Str logName, Str destPath, Str failMsg, Str failTitle) {
    auto* job = new PdfToolJob();
    job->toolMain = toolMain;
    job->logName = str::Dup(logName);
    job->destPath = str::Dup(destPath);
    job->failMsg = str::Dup(failMsg);
    job->failTitle = str::Dup(failTitle);
    return job;
}

// tmpPath: the input's temp copy, if any, which the job deletes
void SetPdfToolJobArgs(PdfToolJob* job, char** argv, int argc, Str tmpPath) {
    for (int i = 0; i < argc; i++) {
        job->args.Append(Str(argv[i]));
    }
    if (len(tmpPath) > 0) {
        job->tmpPath = str::Dup(tmpPath);
    }
}

void FreePdfToolJob(PdfToolJob* job) {
    str::Free(job->tmpPath);
    str::Free(job->destPath);
    str::Free(job->logName);
    str::Free(job->failMsg);
    str::Free(job->failTitle);
    delete job;
}

static void PdfToolJobDone(PdfToolJob* job) {
    if (job->res == 0) {
        logf("%s: succeeded\n", job->logName);
    } else {
        logf("%s: failed with %d\n", job->logName, job->res);
    }
    if (job->onFinish.IsValid()) {
        job->onFinish.Call(job);
    } else {
        FinishPdfToolJob(job);
    }
    FreePdfToolJob(job);
}

Str PdfToolJob::CompressionWarning() const {
    if (compressionInputBytes > 0 && file::GetSize(destPath) > compressionInputBytes) {
        return Tr("The compressed PDF is larger than the original.");
    }
    return {};
}

int PdfToolJob::Run() {
    Vec<char*> argv;
    for (Str s : args) {
        VecAppend(argv, CStrTemp(s));
    }
    return RunPdfToolMain(toolMain, len(argv), argv.els);
}

static void PdfToolJobThread(PdfToolJob* job) {
    job->res = job->Run();
    if (len(job->tmpPath) > 0) {
        file::Delete(job->tmpPath);
    }
    uitask::Post(MkFunc0(PdfToolJobDone, job), "PdfToolJobDone");
    AtomicIntDec(&gDangerousThreadCount);
}

// a headless caller (tests) needs the result now
int RunPdfToolJobNow(PdfToolJob* job) {
    int res = job->Run();
    if (len(job->tmpPath) > 0) {
        file::Delete(job->tmpPath);
    }
    FreePdfToolJob(job);
    return res;
}

// the job outlives its progress tasks: PdfToolJobDone is posted after them
static void PostPdfToolJobProgress(PdfToolJob* job, int nDone) {
    AtomicIntSet(&job->nDone, nDone);
    uitask::Post(MkFunc0(PdfToolJobProgress, job), "PdfToolJobProgress");
}

static void InitJob(PdfToolJob* job, Str logName, Str destPath, Str failMsg, Str failTitle) {
    job->logName = str::Dup(logName);
    job->destPath = str::Dup(destPath);
    job->failMsg = str::Dup(failMsg);
    job->failTitle = str::Dup(failTitle);
}

bool CanExportOffice(WindowTab* tab) {
    auto* engine = tab ? tab->GetEngine() : nullptr;
    return !OS_WASM && engine && engine->kind == kindEngineMupdf && !engine->isImageCollection &&
           HasPermission(Perm::DiskAccess | Perm::CopySelection) &&
           (gDisableDocumentRestrictions || engine->allowsCopyingText);
}

Str DocumentExportTitleKey(int cmdId) {
    if (cmdId == CmdExportMarkdownArchive) return TrN("Export as Markdown Archive");
    if (cmdId == CmdExportJson) return TrN("Export as Structured JSON");
    if (cmdId == CmdExportWord) {
        return TrN("Export to Word");
    }
    return cmdId == CmdExportExcel ? TrN("Export to Excel") : TrN("Export as Markdown");
}

Str DocumentExportTitle(int cmdId) {
    return Tr(DocumentExportTitleKey(cmdId));
}

Str DocumentExportExt(int cmdId) {
    if (cmdId == CmdExportMarkdownArchive) return StrL(".mdz");
    if (cmdId == CmdExportJson) return StrL(".json");
    if (cmdId == CmdExportWord) {
        return StrL(".docx");
    }
    return cmdId == CmdExportExcel ? StrL(".xlsx") : StrL(".md");
}

bool DocumentExportPathOk(int cmdId, Str dest) {
    if (cmdId == CmdExportMarkdownArchive) return IsMarkdownArchive(dest);
    return len(dest) && (cmdId == CmdExportMarkdown || str::EqI(path::GetExtTemp(dest), DocumentExportExt(cmdId)));
}

TempStr DocumentExportHintTemp(int cmdId, Str dest) {
    if (!DocumentExportPathOk(cmdId, dest) && cmdId != CmdExportMarkdown) {
        if (cmdId == CmdExportMarkdownArchive) return Tr("Choose a .mdz, .md.zip or .markdown.zip file.");
        if (cmdId == CmdExportJson) return Tr("Choose a .json file.");
        return cmdId == CmdExportWord ? Tr("Choose a .docx file.") : Tr("Choose an .xlsx file.");
    }
    return cmdId == CmdExportExcel ? Tr("Exports detected tables only.") : PageRangeHintTemp();
}

struct OfficeExportJob : PdfToolJob {
    EngineBase* engine = nullptr;
    Vec<int> pages;
    int cmdId = 0;

    ~OfficeExportJob() override { SafeEngineRelease(&engine); }

    int Run() override {
        if (file::Exists(destPath)) {
            str::ReplaceWithCopy(&failMsg, Tr("Choose a new file name for the export."));
            return 1;
        }
        // A writer can fail halfway through a document. Only publish a complete file.
        tmpPath = str::Dup(GetTempFilePathTemp(StrL("exp")));
        if (!len(tmpPath)) {
            return 1;
        }
        if (cmdId == CmdExportMarkdownArchive) {
            Str data = MarkdownArchiveTemp(engine, pages, MarkdownOpts{});
            if (len(data) == 0 || !file::WriteFile(tmpPath, data)) return 1;
        } else if (cmdId == CmdExportJson) {
            if (!ExportStructuredJson(engine, pages, tmpPath)) return 1;
        } else if (cmdId == CmdExportExcel) {
            auto result = ExportTablesToXlsx(engine, pages, tmpPath);
            if (result == TableExportResult::NoTables) {
                str::ReplaceWithCopy(&failMsg, Tr("No tables found on the selected pages."));
            }
            if (result != TableExportResult::Ok) {
                return 1;
            }
        } else if (!EngineMupdfSaveAsDocx(engine, pages, tmpPath)) {
            return 1;
        }
        return file::Copy(destPath, tmpPath, true) ? 0 : 1;
    }
};

PdfToolJob* NewOfficeExportJob(WindowTab* tab, int cmdId, const Vec<int>& pages, Str dest) {
    if (!CanExportOffice(tab) || !DocumentExportPathOk(cmdId, dest)) {
        return nullptr;
    }
    auto* job = new OfficeExportJob();
    job->cmdId = cmdId;
    Str error = cmdId == CmdExportMarkdownArchive ? Tr("Couldn't save the Markdown archive.")
                : cmdId == CmdExportJson          ? Tr("Couldn't save the JSON file.")
                : cmdId == CmdExportExcel         ? Tr("Couldn't save the Excel workbook.")
                                                  : Tr("Couldn't save the Word document.");
    InitJob(job, StrL("OfficeExport"), dest, error, DocumentExportTitle(cmdId));
    job->engine = tab->GetEngine();
    job->engine->AddRef();
    job->pages = pages;
    job->done = PdfToolDone::ShowDest;
    return job;
}

// stamps a clone of the document: cloning off the UI thread is safe
// (thumbnails do it) and the reference keeps the engine alive
struct StampJob : PdfToolJob {
    EngineBase* engine = nullptr;
    bool watermark = true;
    Str text; // owned
    Vec<int> pages;
    int posIdx = 0;

    ~StampJob() override {
        SafeEngineRelease(&engine);
        str::Free(text);
    }
    int Run() override {
        Vec<PdfStamp> stamps;
        DialogStamps(watermark, text, pages, posIdx, stamps);
        Str err;
        if (StampPdfToFile(engine, stamps, destPath, &err)) {
            return 0;
        }
        logf("StampJob: failed: %s\n", err);
        str::ReplaceWithCopy(&failMsg, err);
        return 1;
    }
};

PdfToolJob* NewStampJob(EngineBase* engine, bool watermark, Str text, const Vec<int>& pages, int posIdx, Str destPath) {
    auto* job = new StampJob();
    Str title = watermark ? Tr("Add Watermark") : Tr("Add Page Numbers");
    InitJob(job, StrL("PdfStampDoIt"), destPath, {}, title);
    engine->AddRef();
    job->engine = engine;
    job->watermark = watermark;
    job->text = str::Dup(text);
    job->pages = pages;
    job->posIdx = posIdx;
    return job;
}

bool ParsePdfAdjustAngle(Str text, float& angle) {
    float value = 0;
    str::TrimWs(text);
    if (str::IsNull(str::Parse(text, "%f%$", &value)) || !isfinite(value) || fabsf(value) > 180.f) {
        return false;
    }
    angle = value;
    return true;
}

int PdfAdjustmentQuarter(PdfPageAdjustment adjustment) {
    if (adjustment.flip != PdfPageFlip::None || fmodf(adjustment.angle, 90.f) != 0) {
        return -1;
    }
    return ((int)adjustment.angle / 90 + 4) % 4;
}

float RotatePdfAngle(float angle, int degrees) {
    return remainderf(angle + degrees, 360.f);
}

PdfPageAdjustment PdfAdjustmentFromView(DisplayModel* dm) {
    PdfPageAdjustment res;
    if (!dm) {
        return res;
    }
    int rotation = dm->GetRotation();
    if (dm->GetMirror()) {
        // the view is mirrored after it's rotated, the adjustment flips first:
        // the same result takes the opposite angle
        res.flip = PdfPageFlip::Horizontal;
        rotation = -rotation;
    }
    res.angle = RotatePdfAngle(0, rotation);
    return res;
}

TempStr PdfAdjustPagesTemp(PdfPageAdjustment fromView, int currentPage, int pageCount) {
    if (fromView == PdfPageAdjustment{} || pageCount == 1) {
        return fmt("%d", currentPage);
    }
    return fmt("1-%d", pageCount);
}

void PdfAdjustFlipLabels(StrVec& items) {
    items.Append(Tr("None"));
    items.Append(Tr("Horizontal"));
    items.Append(Tr("Vertical"));
    items.Append(Tr("Both"));
}

void PdfAdjustCornerLabels(StrVec& items) {
    items.Append(Tr("Keep full page"));
    items.Append(Tr("Trim corners"));
}

// Find the rotation that concentrates text and rules into horizontal rows.
static double SkewScore(const Vec<Point>& ink, Vec<float>& rows, float angle, int midX) {
    constexpr float kRadPerDegree = 0.01745329252f;
    float slope = tanf(angle * kRadPerDegree);
    int pad = midX / 2 + 2;
    for (float& row : rows) {
        row = 0;
    }
    for (Point pt : ink) {
        float y = pt.y + pad + (pt.x - midX) * slope;
        int row = (int)y;
        float fraction = y - row;
        rows[row] += 1.f - fraction;
        rows[row + 1] += fraction;
    }
    double score = 0;
    for (float row : rows) {
        score += row * row;
    }
    return score;
}

float DetectPdfPageSkew(EngineBase* engine, int pageNo) {
    constexpr int kDetectSize = 560;
    constexpr int kMaxSkew = 12;
    Pixmap* px = RenderPdfAdjustment(engine, pageNo, {}, kDetectSize);
    if (!px) {
        return 0;
    }
    Vec<Point> ink;
    int midX = px->width / 2;
    int height = px->height;
    int marginX = px->width / 16;
    int marginY = height / 16;
    for (int y = marginY; y < height - marginY; y++) {
        const u8* row = px->data + y * px->stride;
        for (int x = marginX; x < px->width - marginX; x++) {
            const u8* pixel = row + 4 * x;
            if (pixel[0] + pixel[1] + pixel[2] < 3 * 150) {
                VecAppend(ink, Point{x, y});
            }
        }
    }
    FreePixmap(px);
    if (len(ink) < 80 || len(ink) > midX * height) {
        return 0;
    }
    Vec<float> rows;
    VecAppendBlanks(rows, height + midX + 8);
    double baseline = SkewScore(ink, rows, 0, midX);
    double best = baseline;
    int bestStep = 0;
    for (int step = -10 * kMaxSkew; step <= 10 * kMaxSkew; step += 10) {
        double score = SkewScore(ink, rows, step / 10.f, midX);
        if (score > best) {
            best = score;
            bestStep = step;
        }
    }
    int low = std::max(-10 * kMaxSkew, bestStep - 9);
    int high = std::min(10 * kMaxSkew, bestStep + 9);
    for (int step = low; step <= high; step++) {
        double score = SkewScore(ink, rows, step / 10.f, midX);
        if (score > best) {
            best = score;
            bestStep = step;
        }
    }
    return best > 1.04 * baseline ? bestStep / 10.f : 0;
}

struct PdfAdjustJob : PdfToolJob {
    EngineBase* engine = nullptr;
    Vec<int> pages;
    PdfPageAdjustment adjustment;

    ~PdfAdjustJob() override { SafeEngineRelease(&engine); }
    int Run() override { return SaveAdjustedPdf(engine, pages, adjustment, destPath) ? 0 : 1; }
};

PdfToolJob* NewPdfAdjustJob(EngineBase* engine, const Vec<int>& pages, PdfPageAdjustment adjustment, Str destPath) {
    auto* job = new PdfAdjustJob();
    InitJob(job, StrL("AdjustPdfPages"), destPath, Tr("Couldn't save the adjusted PDF."), Tr("Adjust PDF Pages"));
    engine->AddRef();
    job->engine = engine;
    job->pages = pages;
    job->adjustment = adjustment;
    return job;
}

// Named paper sizes and custom dimensions in displayed points.
bool ParsePdfLayoutSize(Str value, bool landscape, SizeF& size) {
    str::TrimWsBoth(value);
    constexpr float mm = 72.f / 25.4f;
    if (str::EqI(value, StrL("a4"))) {
        size = {210 * mm, 297 * mm};
    } else if (str::EqI(value, StrL("a3"))) {
        size = {297 * mm, 420 * mm};
    } else if (str::EqI(value, StrL("a5"))) {
        size = {148 * mm, 210 * mm};
    } else if (str::EqI(value, StrL("letter"))) {
        size = {612, 792};
    } else if (str::EqI(value, StrL("legal"))) {
        size = {612, 1008};
    } else if (len(value)) {
        char* end = nullptr;
        float width = strtof(CStrTemp(value), &end);
        if (*end != 'x' && *end != 'X') {
            return false;
        }
        float height = strtof(end + 1, &end);
        Str suffix(end);
        float unit = 1;
        if (str::EqI(suffix, StrL("mm"))) {
            unit = mm;
        } else if (str::EqI(suffix, StrL("cm"))) {
            unit = 10 * mm;
        } else if (str::EqI(suffix, StrL("in"))) {
            unit = 72;
        } else if (len(suffix) && !str::EqI(suffix, StrL("pt"))) {
            return false;
        }
        size = {width * unit, height * unit};
    } else {
        return false;
    }
    if (landscape && size.dy > size.dx) {
        std::swap(size.dx, size.dy);
    }
    return size.dx >= 1 && size.dy >= 1 && size.dx <= 14400 && size.dy <= 14400;
}

// A sheet has two sides. Work inwards from the covers, padding the end
// of the document with blank pages to a multiple of four.
static void BookletCells(const Vec<int>& pages, bool rtl, Vec<int>& cells) {
    int count = (len(pages) + 3) / 4 * 4;
    for (int i = 0; i < count / 2; i++) {
        int nearPage = i < len(pages) ? pages[i] : 0;
        int farIndex = count - i - 1;
        int farPage = farIndex < len(pages) ? pages[farIndex] : 0;
        bool nearLeft = (i % 2 == 1) != rtl;
        VecAppend(cells, nearLeft ? nearPage : farPage);
        VecAppend(cells, nearLeft ? farPage : nearPage);
    }
}

bool SetPdfSheetGrid(PdfSheetLayout& sheet, bool booklet, int perSheet) {
    sheet.columns = booklet ? 2 : (int)sqrt((double)perSheet);
    sheet.rows = perSheet / sheet.columns;
    if (!booklet && sheet.size.dx > sheet.size.dy) {
        std::swap(sheet.columns, sheet.rows);
    }
    return 2 * sheet.margin + (sheet.columns - 1) * sheet.gutter < sheet.size.dx &&
           2 * sheet.margin + (sheet.rows - 1) * sheet.gutter < sheet.size.dy;
}

void PdfSheetCells(const PdfSheetLayout& sheet, const Vec<int>& pages, bool booklet, bool column, bool rtl,
                   Vec<int>& cells) {
    int perSheet = sheet.columns * sheet.rows;
    if (booklet) {
        BookletCells(pages, rtl, cells);
    } else {
        VecAppendBlanks(cells, ((len(pages) + perSheet - 1) / perSheet) * perSheet);
        for (int i = 0; i < len(pages); i++) {
            int k = i % perSheet;
            int row = column ? k % sheet.rows : k / sheet.columns;
            int col = column ? k / sheet.rows : k % sheet.columns;
            if (rtl) {
                col = sheet.columns - 1 - col;
            }
            cells[i - k + row * sheet.columns + col] = pages[i];
        }
    }
}

static TempStr MatchLabelTemp(EngineBase* engine, int page) {
    TempStr key = str::DupTemp(engine->GetPageLabelTemp(page));
    str::TrimWSInPlace(key, str::TrimOpt::Both);
    str::Builder folded;
    for (int i = 0; i < len(key);) {
        char bytes[4];
        int n = 0;
        str::Utf8Encode(bytes, n, FoldCaseRune(Utf8CodepointNext(key, i)));
        folded.Append(Str(bytes, n));
    }
    return ToStrTemp(folded);
}

// Queue equal labels in page order. A revised page may only be used once.
void PlanPdfReplacements(EngineBase* base, EngineBase* revised, bool byIndex, bool append, Vec<PdfReplacement>& plan) {
    int count = revised->PageCount();
    Vec<int> next;
    VecAppendBlanks(next, count + 1);
    dict::StrToInt first;
    EngineMupdfIncludeCustomPageLabels(revised);
    if (!byIndex) {
        EngineMupdfIncludeCustomPageLabels(base);
        for (int i = count; i > 0; i--) {
            AutoArenaSavepoint scratch;
            Str label = MatchLabelTemp(revised, i);
            if (len(label)) {
                first.Remove(label, &next[i]);
                first.Insert(label, i);
            }
        }
    }
    Vec<u8> used;
    VecAppendBlanks(used, count + 1);
    for (int i = 1; i <= base->PageCount(); i++) {
        int j = 0;
        if (byIndex) {
            if (i > count) {
                break;
            }
            j = i;
        } else {
            AutoArenaSavepoint scratch;
            Str label = MatchLabelTemp(base, i);
            if (!first.Remove(label, &j)) {
                continue;
            }
            if (next[j]) {
                first.Insert(label, next[j]);
            }
        }
        used[j] = 1;
        VecAppend(plan, PdfReplacement{i, j, revised->GetPageLabelTemp(j)});
    }
    if (append) {
        for (int j = 1; j <= count; j++) {
            if (!used[j]) {
                VecAppend(plan, PdfReplacement{0, j, revised->GetPageLabelTemp(j)});
            }
        }
    }
}

static int LabelNumber(Str s) {
    str::TrimWsBoth(s);
    int n = ParseInt(s);
    return n > 0 && str::Eq(s, fmt("%d", n)) ? n : 0;
}

Str ParseLabelRange(PdfLabelRange& range, int count, Str pages, Str start, bool singleToEnd) {
    int dash = str::IndexOfChar(pages, '-');
    range.first = LabelNumber(dash < 0 ? pages : Str(pages.s, dash));
    range.last =
        dash < 0 ? (singleToEnd ? 0 : range.first) : LabelNumber(Str(pages.s + dash + 1, len(pages) - dash - 1));
    if (range.first < 1 || range.first > count || (dash >= 0 && (range.last < range.first || range.last > count))) {
        return Tr("Enter one page or a range such as 2-5.");
    }
    if (range.style == '-') {
        range.prefix = {};
        range.start = range.first;
    } else if (!range.style) {
        range.start = 1;
        if (!len(range.prefix)) return Tr("Enter a prefix for the label.");
    } else {
        range.start = LabelNumber(start);
        if (!range.start || range.start > INT_MAX - count) return Tr("Enter a positive starting number.");
        if (range.style != 'D' && range.start > 100000) return Tr("Choose a smaller starting number.");
    }
    if (range.restart && !range.last) return Tr("Specify the last page before restarting numbering.");
    return {};
}

static constexpr char kLabelStyles[] = {'D', 'r', 'R', 'a', 'A', 0, '-'};

// Presets are regular named annotation commands, so they also work in
// the command palette and can be assigned a key or toolbar button.
static int PresetCmd(Annotation* a) {
    if (!a) return 0;
    auto type = Type(a);
    if (type == AnnotationType::Redact || type == AnnotationType::Stamp || type == AnnotationType::Link ||
        type == AnnotationType::FileAttachment || type == AnnotationType::Popup)
        return 0;
    for (int cmd = CmdCreateAnnotFirst; cmd <= CmdCreateAnnotLast; cmd++) {
        if (CmdIdToAnnotationType(cmd) == type) return cmd;
    }
    return 0;
}

static void AppendPresetColor(str::Builder& s, Str arg, PdfColor color) {
    if (color == (PdfColor)kColorUnset || !color) return;
    u8 r, g, b, a;
    UnpackPdfColor(color, r, g, b, a);
    s.Append(fmt(" %s=#%02x%02x%02x", arg, r, g, b));
}

static TempStr PresetDefinition(Annotation* a) {
    int id = PresetCmd(a);
    if (!id) return {};
    auto tp = Type(a);
    str::Builder s;
    s.Append(GetCommandName(id));
    if (tp == AnnotationType::FreeText) {
        AppendPresetColor(s, kCmdArgColor, DefaultAppearanceTextColor(a));
        AppendPresetColor(s, kCmdArgBgColor, GetColor(a));
        s.Append(fmt(" textsize=%d", DefaultAppearanceTextSize(a)));
    } else if (AnnotationSupportsColor(tp))
        AppendPresetColor(s, kCmdArgColor, GetColor(a));
    if (AnnotationSupportsInteriorColor(tp)) AppendPresetColor(s, kCmdArgInteriorColor, InteriorColor(a));
    if (AnnotationSupportsBorder(tp)) s.Append(fmt(" borderwidth=%d", BorderWidth(a)));
    if (AnnotationSupportsOpacity(tp)) s.Append(fmt(" opacity=%d", (Opacity(a) * 100 + 127) / 255));
    return ToStrTemp(s);
}

static bool IsPreset(Shortcut* sc) {
    if (!len(sc->name)) return false;
    auto* cmd = FindCustomCommand(sc->cmdId);
    return cmd && cmd->origId >= CmdCreateAnnotFirst && cmd->origId <= CmdCreateAnnotLast;
}

static Str SavePreset(WindowTab* tab, Str name) {
    auto def = PresetDefinition(tab->selectedAnnotation);
    if (!len(def)) return Tr("Select a text note, markup or shape first.");
    str::TrimWsBoth(name);
    if (!len(name)) return Tr("Enter a preset name.");
    for (auto* sc : *gSettings->shortcuts) {
        if (str::EqI(name, sc->name)) return Tr("That name is already in use.");
    }
    auto* base = CreateCommandFromDefinition(def);
    if (!base) return Tr("Could not save this preset.");
    auto* sc = AllocStruct<Shortcut>();
    sc->name = str::Dup(name);
    sc->cmd = str::Dup(def);
    sc->cmdId = CloneCustomCommand(base, name, {})->id;
    VecAppend(*gSettings->shortcuts, sc);
    ScheduleSaveSettings();
    return {};
}

Str PdfLayoutTitleKey(int cmdId) {
    switch (cmdId) {
        case CmdFindReplace:
            return TrN("Find and Replace");
        case CmdFindRedact:
            return TrN("Find and Redact");
        case CmdPdfInterleave:
            return TrN("Interleave Pages");
        case CmdSaveAnnotationPreset:
            return TrN("Save Annotation Preset");
        case CmdUseAnnotationPreset:
            return TrN("Use Annotation Preset");
        case CmdReviewAnnotations:
            return TrN("Review Annotations");
        case CmdPdfEditPageLabels:
            return TrN("Edit Page Labels");
        case CmdPdfHeadersFooters:
            return TrN("Add Headers and Footers");
        case CmdPdfPoster:
            return TrN("Poster Printing");
        case CmdPdfNup:
            return TrN("Multiple Pages per Sheet");
        case CmdPdfBooklet:
            return TrN("Create Booklet");
        case CmdPdfResizePages:
            return TrN("Resize Pages");
        case CmdPdfAddMargins:
            return TrN("Add Margins");
        case CmdPdfReplacePages:
            return TrN("Replace Pages from PDF");
    }
    return {};
}

Str PdfLayoutTitle(int cmdId) {
    return Tr(PdfLayoutTitleKey(cmdId));
}

void PdfLayoutForm::Add(PdfLayoutField& field, Str label, Str text, Str note) {
    field.labelKey = label;
    field.text = text;
    field.noteKey = note;
    rows[n++] = &field;
}

Str PdfLayoutForm::NoteTemp(const PdfLayoutField* field) const {
    if (field == &pages && !len(field->noteKey)) {
        return PageRangeHintTemp();
    }
    if (field == &posterSize) {
        return RtlPercentagesTemp(Tr(field->noteKey));
    }
    return len(field->noteKey) ? Tr(field->noteKey) : Str{};
}

void PdfLayoutForm::ChoiceLabels(const PdfLayoutField* field, StrVec& labels) const {
    for (Str key : field->choices) {
        if (cmdId == CmdUseAnnotationPreset && !noPresets) {
            labels.Append(key);
        } else {
            labels.Append(Tr(key));
        }
    }
    if (cmdId == CmdReviewAnnotations && field == &scope) {
        for (int i = 0; i < (int)ReviewStatus::Count; i++) labels.Append(ReviewLabel((ReviewStatus)i));
    }
}

PdfLayoutForm::~PdfLayoutForm() {
    SafeEngineRelease(&posterEngine);
    str::Free(report);
    str::Free(lastQuery);
    str::Free(lastRange);
}

bool PdfLayoutForm::IsSearch() const {
    return cmdId == CmdFindReplace || cmdId == CmdFindRedact;
}
bool PdfLayoutForm::InPlace() const {
    return IsSearch() || cmdId == CmdSaveAnnotationPreset || cmdId == CmdUseAnnotationPreset ||
           cmdId == CmdReviewAnnotations;
}
Str PdfLayoutForm::ActionText() const {
    if (cmdId == CmdPdfPoster && output.sel) return Tr("Save and Print...");
    if (cmdId == CmdFindReplace) return scope.sel ? Tr("Replace All") : Tr("Replace");
    if (cmdId == CmdFindRedact) return scope.sel == 2 ? Tr("Check") : scope.sel ? Tr("Mark All") : Tr("Mark");
    if (cmdId == CmdSaveAnnotationPreset) return Tr("Save Preset");
    if (cmdId == CmdUseAnnotationPreset) return Tr("Use Preset");
    if (cmdId == CmdReviewAnnotations) return Tr("Show Annotations");
    return Tr("Save PDF");
}

void PdfLayoutForm::Init(int cmd, WindowTab* tab, int currentPage) {
    auto* engine = tab->GetEngine();
    cmdId = cmd;
    encrypted = EngineMupdfIsEncrypted(engine);
    if (cmd == CmdSaveAnnotationPreset) {
        Add(query, TrN("Name"));
        return;
    }
    if (cmd == CmdUseAnnotationPreset) {
        Add(matchMode, TrN("Preset"));
        for (auto* sc : *gSettings->shortcuts) {
            if (IsPreset(sc)) matchMode.choices.Append(sc->name);
        }
        noPresets = !len(matchMode.choices);
        if (noPresets) matchMode.choices.Append(TrN("No saved presets"));
        return;
    }
    if (cmd == CmdReviewAnnotations) {
        Add(matchMode, TrN("Sort by"));
        for (Str s : {TrN("Page"), TrN("Type"), TrN("Author"), TrN("Modified"), TrN("Review status")})
            matchMode.choices.Append(s);
        matchMode.sel = tab->reviewSort;
        Add(order, TrN("Order"));
        order.choices.Append(TrN("Ascending"));
        order.choices.Append(TrN("Descending"));
        order.sel = tab->reviewDescending ? 1 : 0;
        Add(scope, TrN("Status"));
        scope.choices.Append(TrN("All"));
        scope.sel = tab->reviewFilter;
        return;
    }
    if (IsSearch()) {
        auto* win = tab->win;
        Add(query, TrN("Find"), FindEditTextTemp(win));
        if (cmd == CmdFindReplace) Add(replacement, TrN("Replace with"));
        Add(pages, TrN("Pages"), fmt("1-%d", engine->PageCount()));
        Add(matchMode, TrN("Match"));
        for (Str label : {TrN("Any case"), TrN("Match case"), TrN("Whole words"), TrN("Whole words, match case")})
            matchMode.choices.Append(label);
        if (cmd == CmdFindRedact) {
            for (Str label : {TrN("Email addresses"), TrN("Phone numbers"), TrN("IBANs"), TrN("Credit card numbers")})
                matchMode.choices.Append(label);
        }
        matchMode.sel = (win->findMatchCase ? 1 : 0) + (win->findMatchWholeWord ? 2 : 0);
        Add(scope, TrN("Apply to"));
        scope.choices.Append(TrN("Selected match"));
        scope.choices.Append(TrN("All matches"));
        if (cmd == CmdFindRedact) scope.choices.Append(TrN("Check remaining text"));
        return;
    }
    if (cmd == CmdPdfInterleave) {
        preview = Tr("Preview");
        Add(pages, TrN("Pages"), fmt("1-%d", engine->PageCount()), TrN("One range, e.g. 1-10"));
        Add(order, TrN("Action"));
        order.choices.Append(TrN("Interleave"));
        order.choices.Append(TrN("Deinterleave"));
        Add(following, TrN("Back pages"));
        following.choices.Append(TrN("Same order"));
        following.choices.Append(TrN("Reverse order"));
        return;
    }
    if (cmd == CmdPdfEditPageLabels) {
        auto range = EngineMupdfLabelRangeTemp(engine, currentPage);
        Str section = range.first == range.last ? fmt("%d", range.first) : fmt("%d-%d", range.first, range.last);
        Add(pages, TrN("Pages"), section, TrN("Physical page numbers"));
        Add(labelStyle, TrN("Style"));
        for (Str label : {StrL("1, 2, 3"), StrL("i, ii, iii"), StrL("I, II, III"), StrL("a, b, c"), StrL("A, B, C"),
                          TrN("Prefix only"), TrN("Reset to page numbers")}) {
            labelStyle.choices.Append(label);
        }
        for (int i = 0; i < dimofi(kLabelStyles); i++) {
            if (range.style == kLabelStyles[i]) labelStyle.sel = i;
        }
        Add(prefix, TrN("Prefix"), range.prefix);
        Add(start, TrN("Start at"), fmt("%d", range.start));
        Add(following, TrN("After range"));
        following.choices.Append(TrN("Keep existing labels"));
        following.choices.Append(TrN("Restart at 1"));
        // The Windows dialog creates its footer before the first validation.
        preview = Tr("Preview");
        return;
    }
    if (cmd == CmdPdfReplacePages) {
        Add(revised, TrN("Revised"));
        Add(match, TrN("Match by"));
        match.choices.Append(TrN("Page label"));
        match.choices.Append(TrN("Page number"));
        Add(unmatched, TrN("Extra pages"));
        unmatched.choices.Append(TrN("Ignore"));
        unmatched.choices.Append(TrN("Append at the end"));
        return;
    }
    Add(pages, TrN("Pages"), cmd == CmdPdfPoster ? fmt("%d", currentPage) : fmt("1-%d", engine->PageCount()));
    if (cmd == CmdPdfHeadersFooters) {
        auto& defaults = gSettings->pdfHeadersFooters;
        Add(headerFooter[0], TrN("Header left"), defaults.headerLeft);
        Add(headerFooter[1], TrN("Header center"), defaults.headerCenter);
        Add(headerFooter[2], TrN("Header right"), defaults.headerRight);
        Add(headerFooter[3], TrN("Footer left"), defaults.footerLeft);
        Add(headerFooter[4], TrN("Footer center"), defaults.footerCenter);
        Add(headerFooter[5], TrN("Footer right"), defaults.footerRight);
        Add(fontSize, TrN("Font size"), fmt("%g", defaults.fontSize), StrL("pt"));
        Add(margin, TrN("Margin"), fmt("%g", defaults.margin), StrL("pt"));
        return;
    }
    if (cmd == CmdPdfAddMargins) {
        Add(left, TrN("Left"), StrL("18"), StrL("pt"));
        Add(top, TrN("Top"), StrL("18"), StrL("pt"));
        Add(right, TrN("Right"), StrL("18"), StrL("pt"));
        Add(bottom, TrN("Bottom"), StrL("18"), StrL("pt"));
        Add(fit, TrN("Content"));
        fit.choices.Append(TrN("Keep specified margins"));
        fit.choices.Append(TrN("Center on page"));
        return;
    }
    Add(paper, TrN("Paper"), StrL("A4"), StrL("A3, A4, A5, Letter, Legal, 210x297mm"));
    if (cmd != CmdPdfBooklet) {
        Add(orientation, TrN("Layout"));
        orientation.choices.Append(TrN("As specified"));
        orientation.choices.Append(TrN("Landscape"));
    }
    if (cmd == CmdPdfPoster) {
        posterEngine = engine;
        engine->AddRef();
        Add(posterSize, TrN("Grid or scale"), StrL("2x2"), TrN("Columns x rows or 150%"));
        Add(overlap, TrN("Overlap"), StrL("18"), StrL("pt"));
        Add(margin, TrN("Margin"), StrL("24"), StrL("pt"));
        Add(marks, TrN("Guides"));
        for (auto label : {TrN("Cut marks and labels"), TrN("Cut marks"), TrN("Labels"), TrN("None")}) {
            marks.choices.Append(label);
        }
        Add(output, TrN("Output"));
        output.choices.Append(TrN("Save PDF"));
        output.choices.Append(TrN("Save and Print..."));
        preview = Tr("Preview");
        return;
    }
    if (cmd == CmdPdfResizePages) {
        Add(fit, TrN("Content"));
        fit.choices.Append(TrN("Scale to fit"));
        fit.choices.Append(TrN("Center at original size"));
        return;
    }
    if (cmd == CmdPdfNup) {
        Add(count, TrN("Per sheet"));
        for (int value : {2, 4, 6, 9, 16}) {
            count.choices.Append(fmt("%d", value));
        }
        count.sel = 1;
        Add(order, TrN("Order"));
        order.choices.Append(TrN("By row"));
        order.choices.Append(TrN("By column"));
        order.choices.Append(TrN("Right to left"));
        Add(rotation, TrN("Rotation"));
        rotation.choices.Append(TrN("Rotate to fit"));
        rotation.choices.Append(TrN("Keep orientation"));
    } else {
        Add(order, TrN("Binding"));
        order.choices.Append(TrN("Left edge"));
        order.choices.Append(TrN("Right edge"));
    }
    Add(margin, TrN("Margin"), StrL("24"), StrL("pt"));
    Add(gap, TrN("Gutter"), StrL("12"), StrL("pt"));
}

// A line edit rewrites the PDF content stream. Process lines in reverse,
// reloading after each edit, and never search newly inserted text in this pass.
static bool ReplacePdfLine(EngineBase* engine, PdfPageContent* content, int idx, Str line,
                           const Vec<PdfTextMatch>& hits, int only, Str replacement, const char** why) {
    str::Builder output;
    int pos = 0;
    for (int i = 0; i < len(hits); i++) {
        if (only >= 0 && only != i) continue;
        auto hit = hits[i];
        output.Append(Str(line.s + pos, hit.start - pos));
        output.Append(replacement);
        pos = hit.end;
    }
    output.Append(Str(line.s + pos, len(line) - pos));
    Str updated = ToStr(output);
    if (str::Eq(line, updated)) return false;
    return len(updated) ? PdfContentSetText(engine, content, idx, updated, why)
                        : PdfContentDeleteElem(engine, content, idx);
}

static void PreviewPdfHit(WindowTab* tab, int page, RectF rect) {
    MainWindow* win = tab->win;
    auto* dm = tab->AsFixed();
    DeleteOldSelectionInfo(win, true);
    dm->GoToPage(page, true);
    if (!rect.IsEmpty()) {
        tab->selectionOnPage = new Vec<SelectionOnPage>();
        VecAppend(*tab->selectionOnPage, SelectionOnPage(page, &rect));
        win->showSelection = true;
        dm->ScrollScreenToRect(page, dm->CvtToScreen(page, rect));
    }
    ScheduleRepaint(win, 0);
}

void PdfLayoutForm::RunInPlace(WindowTab* tab, bool findNext) {
    if (!tab || tab != tab->win->CurrentTab() || !tab->AsFixed() || !IsPdfDoc(tab)) {
        str::ReplaceWithCopy(&report, Tr("Return to the original PDF."));
        return;
    }
    auto* win = tab->win;
    auto* engine = tab->GetEngine();
    if (cmdId == CmdSaveAnnotationPreset) {
        Str err = SavePreset(tab, query.text);
        done = !len(err);
        str::ReplaceWithCopy(&report, err);
        return;
    }
    if (cmdId == CmdUseAnnotationPreset) {
        for (auto* sc : *gSettings->shortcuts) {
            if (IsPreset(sc) && str::Eq(sc->name, matchMode.choices[matchMode.sel])) {
                presetCommand = sc->cmdId;
                done = true;
                return;
            }
        }
        str::ReplaceWithCopy(&report, Tr("No saved presets."));
        return;
    }
    if (cmdId == CmdReviewAnnotations) {
        tab->reviewSort = matchMode.sel;
        tab->reviewDescending = order.sel != 0;
        tab->reviewFilter = scope.sel;
        if (!IsFloatingAnnotListVisible(win)) ToggleFloatingAnnotList(win);
        RefreshAnnotFilterAnnotations(win);
        done = true;
        return;
    }
    if (!IsSearch()) return;
    Vec<int> selected;
    SearchPattern pattern = matchMode.sel >= 4 ? (SearchPattern)(matchMode.sel - 3) : SearchPattern::Literal;
    if ((!len(query.text) && pattern == SearchPattern::Literal) ||
        !ParseDeletePages(pages.text, engine->PageCount(), selected))
        return;
    AbortFinding(win, true);
    if (!str::Eq(lastQuery, query.text) || !str::Eq(lastRange, pages.text) || lastMode != matchMode.sel) {
        str::ReplaceWithCopy(&lastQuery, query.text);
        str::ReplaceWithCopy(&lastRange, pages.text);
        lastMode = matchMode.sel;
        selectedMatch = -1;
        matchPreviewed = false;
    }
    bool redact = cmdId == CmdFindRedact;
    bool check = redact && scope.sel == 2 && !findNext;
    bool all = scope.sel == 1 && !findNext;
    bool matchCase = (matchMode.sel & 1) != 0;
    bool whole = (matchMode.sel & 2) != 0;
    int wanted = findNext && matchPreviewed ? selectedMatch + 1 : std::max(0, selectedMatch);
    int total = 0, changed = 0, failed = 0, hitPage = 0, firstPage = 0;
    RectF hitRect, firstRect;
    const char* why = nullptr;
    auto hit = [&](int page, RectF r) {
        if (total == 0) {
            firstRect = r;
            firstPage = page;
        }
        if (total == wanted) {
            hitRect = r;
            hitPage = page;
        }
        total++;
    };
    bool modify = !findNext && !check;
    if (modify) {
        ContentEditForgetPages(win);
        SetSelectedAnnotation(tab, nullptr);
        EngineMupdfBeginOperation(engine, redact ? "Mark search results" : "Replace text");
    }
    for (int page : selected) {
        if (check && pattern == SearchPattern::Literal) {
            // Verification counts extractable text even if a glyph has no box.
            PageText text = engine->ExtractPageText(page);
            Vec<PdfTextMatch> matches;
            if (len(text.text)) FindPdfLineMatches(text.text, query.text, matchCase, whole, matches);
            total += len(matches);
            FreePageText(&text);
            continue;
        }
        if (redact) {
            Vec<Vec<RectF>*> places;
            FindTextBoxes(engine, page, query.text, matchCase, places, whole, pattern);
            defer {
                DeleteVecMembers(places);
            };
            for (auto* boxes : places) {
                bool edit = modify && (all || wanted == total);
                hit(page, len(*boxes) ? (*boxes)[0] : RectF{});
                if (!edit) continue;
                if (!len(*boxes)) failed++;
                for (RectF r : *boxes) {
                    AnnotCreateArgs args{AnnotationType::Redact};
                    args.rect = r.Intersect(engine->PageMediabox(page));
                    args.hasRect = true;
                    if (!args.rect.IsEmpty() && EngineMupdfCreateAnnotation(engine, page, PointF(r.x, r.y), &args))
                        changed++;
                    else
                        failed++;
                }
            }
            continue;
        }
        auto* content = PdfContentLoad(engine, page);
        defer {
            PdfContentFree(content);
        };
        if (!content) {
            failed++;
            continue;
        }
        struct Line {
            int idx, only;
        };
        Vec<Line> lines;
        for (int i = 0; i < PdfContentCount(content); i++) {
            auto* elem = PdfContentElem(content, i);
            if (!elem || elem->kind != PdfElemKind::Text || !len(elem->text)) continue;
            Vec<PdfTextMatch> matches;
            FindPdfLineMatches(elem->text, query.text, matchCase, whole, matches);
            int only = wanted - total;
            if (modify && len(matches) && (all || (only >= 0 && only < len(matches))))
                VecAppend(lines, Line{i, all ? -1 : only});
            for (int j = 0; j < len(matches); j++) hit(page, elem->bbox);
        }
        for (int k = len(lines) - 1; k >= 0; k--) {
            auto line = lines[k];
            auto* elem = PdfContentElem(content, line.idx);
            if (!elem || elem->kind != PdfElemKind::Text) {
                failed += k + 1;
                break;
            }
            Vec<PdfTextMatch> matches;
            FindPdfLineMatches(elem->text, query.text, matchCase, whole, matches);
            if (!len(matches) || line.only >= len(matches) ||
                !ReplacePdfLine(engine, content, line.idx, elem->text, matches, line.only, replacement.text, &why)) {
                failed++;
                continue;
            }
            changed += all ? len(matches) : 1;
            if (k > 0) {
                PdfContentFree(content);
                content = PdfContentLoad(engine, page);
                if (!content) {
                    failed += k;
                    break;
                }
            }
        }
    }
    if (modify) {
        EngineMupdfEndOperation(engine);
        if (changed) {
            ClearFindMatches(win);
            matchPreviewed = false;
            ContentEditRefreshAfterEdit(win);
            RefreshAnnotationLists(tab);
        }
    }
    Str msg;
    if (check) {
        msg = fmt(Tr("Matches in extractable text: %d").s, total);
    } else if (findNext && total) {
        selectedMatch = hitPage ? wanted : 0;
        matchPreviewed = true;
        PreviewPdfHit(tab, hitPage ? hitPage : firstPage, hitPage ? hitRect : firstRect);
        msg = fmt(Tr("Match %d of %d, page %d").s, selectedMatch + 1, total, hitPage ? hitPage : firstPage);
    } else if (failed) {
        msg = fmt(Tr("Changed: %d. Skipped: %d.").s, changed, failed);
        if (why) ShowWarningNotification(win, Str(why), kNotif5SecsTimeOut);
    } else if (!changed) {
        msg = Tr("No matching text found.");
        selectedMatch = -1;
    } else {
        msg = redact ? fmt(Tr("Redaction marks added: %d").s, changed) : fmt(Tr("Replacements: %d").s, changed);
        selectedMatch = all ? -1 : (redact ? wanted + 1 : wanted);
    }
    str::ReplaceWithCopy(&report, msg);
}

Str PdfLayoutForm::Hint() const {
    if (cmdId == CmdPdfPoster) return preview;
    if (cmdId == CmdPdfHeadersFooters) return StrL("%date   %user   %file   %page   %lastpage   {n}   {total}");
    if (len(report)) return report;
    if (cmdId == CmdSaveAnnotationPreset) return Tr("Save the style of the selected annotation.");
    if (cmdId == CmdUseAnnotationPreset) return Tr("Start a new annotation with this style.");
    if (cmdId == CmdReviewAnnotations) return Tr("Export Annotations uses this order and status filter.");
    if (cmdId == CmdFindReplace) return Tr("Editable PDF lines only. Empty replacement deletes text.");
    if (cmdId == CmdFindRedact && matchMode.sel >= 4) return Tr("Pattern ignores Find text. Review each match.");
    if (cmdId == CmdFindRedact) return Tr("Review the marks before applying redactions.");
    if (cmdId == CmdPdfEditPageLabels || cmdId == CmdPdfInterleave) return preview;
    if (encrypted && (cmdId == CmdPdfNup || cmdId == CmdPdfBooklet)) {
        return Tr("The new PDF will be unencrypted.");
    }
    switch (cmdId) {
        case CmdPdfBooklet:
            return Tr("Print double-sided, flip on short edge.");
        case CmdPdfNup:
            return Tr("Pages are placed in the order entered.");
        case CmdPdfResizePages:
            return fit.sel ? Tr("Larger content may be clipped.") : Tr("Preserves proportions.");
        case CmdPdfAddMargins:
            return Tr("72 points = 1 inch");
        case CmdPdfReplacePages:
            return Tr("Unmatched original pages are kept.");
    }
    return {};
}

// Expand the template once. A filename containing "%page" stays literal.
static TempStr HeaderFooterTextTemp(Str text, Str date, Str user, Str file, int page, int last, int index, int total) {
    str::Builder result;
    for (int i = 0; i < len(text);) {
        Str rest(text.s + i, len(text) - i);
        auto replace = [&](Str key, Str value) {
            if (!str::StartsWith(rest, key)) {
                return false;
            }
            result.Append(value);
            i += len(key);
            return true;
        };
        if (text.s[i] == '%' &&
            (replace(StrL("%date"), date) || replace(StrL("%user"), user) || replace(StrL("%file"), file) ||
             replace(StrL("%page"), fmt("%d", page)) || replace(StrL("%lastpage"), fmt("%d", last))))
            continue;
        if (text.s[i] == '{' && (replace(StrL("{n}"), fmt("%d", index)) || replace(StrL("{total}"), fmt("%d", total))))
            continue;
        result.AppendChar(text.s[i++]);
    }
    return ToStrTemp(result);
}

struct PdfLayoutJob : PdfToolJob {
    EngineBase* engine = nullptr;
    EngineBase* revision = nullptr;
    Str src, revised;
    Str headerFooter[6]{};
    float fontSize = 0;
    float margin = 0;
    PdfLabelRange labels;
    Vec<int> pages, cells;
    PdfSheetLayout sheet;
    PdfPageResize resize;
    bool byIndex = false;
    bool interleave = false;
    bool append = false;

    ~PdfLayoutJob() override {
        SafeEngineRelease(&engine);
        SafeEngineRelease(&revision);
        str::Free(src);
        str::Free(revised);
        for (auto& text : headerFooter) str::Free(text);
        str::Free(labels.prefix);
    }

    int Fail(Str msg) {
        str::ReplaceWithCopy(&failMsg, msg);
        return 1;
    }

    int Run() override {
        if (file::Exists(destPath) || path::IsSame(src, destPath) ||
            (len(revised) && path::IsSame(revised, destPath))) {
            return Fail(Tr("Choose a new file name for the output PDF."));
        }
        if (fontSize > 0) {
            char date[32]{};
            struct tm tm;
            if (LocalTime(time(nullptr), &tm)) {
                strftime(date, sizeof date, "%Y-%m-%d", &tm);
            }
            TempStr user = GetEnvVariableTemp(StrL("USER"));
            if (!len(user)) user = GetEnvVariableTemp(StrL("USERNAME"));
            TempStr file = path::GetBaseNameTemp(src);
            const PdfStampPos positions[] = {PdfStampPos::TopLeft,      PdfStampPos::TopCenter,
                                             PdfStampPos::TopRight,     PdfStampPos::BottomLeft,
                                             PdfStampPos::BottomCenter, PdfStampPos::BottomRight};
            Vec<PdfStamp> stamps;
            for (int i = 0; i < len(pages); i++) {
                for (int j = 0; j < dimofi(headerFooter); j++) {
                    if (str::IsEmptyOrWhiteSpace(headerFooter[j])) continue;
                    PdfStamp stamp;
                    stamp.pageNo = pages[i];
                    stamp.pos = positions[j];
                    stamp.size = fontSize;
                    stamp.margin = margin;
                    stamp.text = HeaderFooterTextTemp(headerFooter[j], Str(date), user, file, pages[i],
                                                      engine->PageCount(), i + 1, len(pages));
                    if (len(stamp.text)) VecAppend(stamps, stamp);
                }
            }
            Str err;
            if (!len(stamps)) return Fail(Tr("Enter header or footer text."));
            return StampPdfToFile(engine, stamps, destPath, &err) ? 0 : Fail(err);
        }
        if (labels.last) {
            auto* copy = engine->Clone();
            defer {
                SafeEngineRelease(&copy);
            };
            return copy && EngineMupdfSetPageLabels(copy, labels) && EngineMupdfSaveCopy(copy, destPath) ? 0 : 1;
        }
        if (!interleave && !len(cells) && !len(revised)) {
            return EngineMupdfResizePages(engine, pages, resize, destPath) ? 0 : 1;
        }
        TempStr tmp;
        Str path = PdfToolInputTemp(engine, src, &tmp);
        if (!len(path)) {
            return 1;
        }
        tmpPath = str::Dup(tmp);
        PdfMergeSource base{path, EngineMupdfToolPasswordTemp(engine, src)};
        if (interleave) {
            Vec<PdfMergeSource> sources;
            VecAppend(sources, base);
            Vec<PdfMergePage> selected;
            for (int page : pages) VecAppend(selected, PdfMergePage{0, page});
            return EngineMupdfMergePdfs(sources, selected, destPath) ? 0 : 1;
        }
        if (len(cells)) {
            return EngineMupdfImpose(base, cells, sheet, destPath) ? 0 : 1;
        }
        // Load custom labels on private copies so the toolbar's page labels don't change.
        EngineBase* a = engine->Clone();
        EngineBase* b = revision ? revision->Clone() : CreateEngineMupdfFromFile(revised, FileType::PDF, 96);
        defer {
            SafeEngineRelease(&a);
            SafeEngineRelease(&b);
        };
        if (!a || !b || !EngineMupdfIsPdf(b)) {
            return Fail(Tr("Could not read the PDFs. Open password-protected files first."));
        }
        Vec<PdfReplacement> plan;
        PlanPdfReplacements(a, b, byIndex, append, plan);
        if (!len(plan)) {
            return Fail(Tr("No matching pages. Try matching by page number."));
        }
        TempStr tmpRevision;
        Str input = PdfToolInputTemp(revision, revised, &tmpRevision);
        defer {
            if (len(tmpRevision)) {
                file::Delete(tmpRevision);
            }
        };
        PdfMergeSource other{input, EngineMupdfToolPasswordTemp(revision, revised)};
        return len(input) && EngineMupdfReplacePages(base, other, plan, destPath) ? 0 : 1;
    }
};

static bool LayoutPoints(Str text, float& value) {
    str::TrimWsBoth(text);
    return !str::IsNull(str::Parse(text, "%f%$", &value)) && value >= 0 && value <= 14400;
}

// Empty means valid. Collect the parsed options only when starting the job.
Str PdfLayoutForm::Validate(int pageCount, Str src, Str dest, PdfLayoutJob* save) {
    if (InPlace() && !IsSearch()) {
        if (noPresets) return Tr("Save a preset from a selected annotation first.");
        if (cmdId == CmdSaveAnnotationPreset && str::IsEmptyOrWhiteSpace(query.text)) return Tr("Enter a preset name.");
        return {};
    }
    if (IsSearch()) {
        if (!len(query.text) && matchMode.sel < 4) return Tr("Enter text to find.");
        if (!ParsePdfRange(pages.text, pageCount, nullptr)) return Tr("Invalid page range.");
        return {};
    }
    if (!len(dest) || str::EqI(src, dest) || str::EqI(revised.text, dest)) {
        return Tr("Choose a new output file.");
    }
    if (cmdId == CmdPdfInterleave) {
        Vec<int> selected;
        if (!ParseDeletePages(pages.text, pageCount, selected) || len(selected) < 2 ||
            selected[len(selected) - 1] - selected[0] + 1 != len(selected))
            return Tr("Select a continuous range of at least two pages.");
        int n = len(selected), fronts = (n + 1) / 2;
        int first = selected[0];
        str::Builder sample;
        if (save) save->interleave = true;
        // Drawing the preview only needs the first few entries.
        int last = save ? pageCount : first + std::min(n, 8) - 1;
        for (int page = save ? 1 : first; page <= last; page++) {
            int i = page - first, mapped = page;
            if (i >= 0 && i < n) {
                if (order.sel == 0) {
                    mapped = first + ((i % 2 == 0) ? i / 2 : (following.sel ? n - 1 - i / 2 : fronts + i / 2));
                } else {
                    mapped = first + (i < fronts ? 2 * i : 2 * (following.sel ? n - 1 - i : i - fronts) + 1);
                }
                if (i < 8) sample.Append(fmt("%s%d", i ? StrL(", ") : Str{}, mapped));
            }
            if (save) VecAppend(save->pages, mapped);
        }
        if (n > 8) sample.Append(StrL(", ..."));
        preview = ToStrTemp(sample);
        return {};
    }
    if (cmdId == CmdPdfEditPageLabels) {
        PdfLabelRange range;
        range.style = kLabelStyles[labelStyle.sel];
        range.prefix = prefix.text;
        range.restart = following.sel == 1;
        Str error = ParseLabelRange(range, pageCount, pages.text, start.text, false);
        if (len(error)) return error;
        auto first = PdfPageLabelTemp(range, range.first);
        auto last = PdfPageLabelTemp(range, range.last);
        preview = fmt("%s   %s", Tr("Preview"),
                      range.first == range.last || !range.style ? first : fmt("%s ... %s", first, last));
        if (save) {
            save->labels = range;
            save->labels.prefix = str::Dup(range.prefix);
        }
        return {};
    }
    if (cmdId == CmdPdfReplacePages) {
        if (!len(revised.text) || str::EqI(revised.text, src)) {
            return Tr("Choose a revised PDF.");
        }
        if (save) {
            save->revised = str::Dup(revised.text);
            save->byIndex = match.sel == 1;
            save->append = unmatched.sel == 1;
        }
        return {};
    }
    if (cmdId == CmdPdfPoster) {
        if (!posterEngine || !posterEngine->AllowsPrinting() || !HasPermission(Perm::PrinterAccess)) {
            return Tr("Printing is not allowed.");
        }
        Vec<int> selected;
        if (!ParseDeletePages(pages.text, pageCount, selected) || !len(selected)) return Tr("Invalid page range.");
        PdfSheetLayout sheet;
        sheet.poster = true;
        if (!ParsePdfLayoutSize(paper.text, orientation.sel == 1, sheet.size)) return Tr("Invalid paper size.");
        sheet.cutMarks = marks.sel == 0 || marks.sel == 1;
        sheet.labels = marks.sel == 0 || marks.sel == 2;
        if (!LayoutPoints(margin.text, sheet.margin) || !LayoutPoints(overlap.text, sheet.overlap)) {
            return Tr("Check the margin and overlap.");
        }
        if ((sheet.cutMarks || sheet.labels) && sheet.margin < 18) return Tr("Guides need a margin of at least 18 pt.");
        Str spec = posterSize.text;
        str::TrimWsBoth(spec);
        if (str::EndsWith(spec, StrL("%"))) {
            spec.len--;
            if (!LayoutPoints(spec, sheet.posterScale) || sheet.posterScale <= 0) return Tr("Invalid scale.");
            sheet.posterScale /= 100;
        } else if (str::IsNull(str::Parse(spec, "%dx%d%$", &sheet.columns, &sheet.rows))) {
            return RtlPercentagesTemp(Tr("Enter a grid like 2x3 or a scale like 150%."));
        }
        PdfPosterGrid grid;
        auto page = posterEngine->PageMediabox(selected[0]);
        if (!PdfPosterGridForPage(page.Size(), sheet, grid) || len(selected) > 10000 / (grid.columns * grid.rows)) {
            return Tr("Check the grid, paper size, margin and overlap.");
        }
        preview = fmt(Tr("Page %d: %d x %d sheets at %.1f%%").s, selected[0], grid.columns, grid.rows,
                      (double)grid.scale * 100);
        preview = RtlPercentagesTemp(preview);
        if (encrypted) preview = fmt("%s   %s", preview, Tr("The new PDF will be unencrypted."));
        if (save) {
            save->cells = selected;
            save->sheet = sheet;
            if (output.sel) save->done = PdfToolDone::PrintDest;
        }
        return {};
    }
    bool booklet = cmdId == CmdPdfBooklet;
    bool impose = booklet || cmdId == CmdPdfNup;
    Vec<int> selected;
    bool valid;
    if (!save) {
        valid = ParsePdfRange(pages.text, pageCount, nullptr);
    } else if (impose) {
        valid = ParsePdfPageOrder(pages.text, pageCount, selected);
    } else {
        valid = ParseDeletePages(pages.text, pageCount, selected);
    }
    if (!valid) {
        return Tr("Invalid page range.");
    }
    if (cmdId == CmdPdfHeadersFooters) {
        bool any = false;
        for (auto& field : headerFooter) {
            if (!str::IsEmptyOrWhiteSpace(field.text)) any = true;
        }
        if (!any) return Tr("Enter header or footer text.");
        float size, inset;
        if (!LayoutPoints(fontSize.text, size) || size <= 0 || !LayoutPoints(margin.text, inset)) {
            return Tr("Use a positive font size and a non-negative margin.");
        }
        if (save) {
            save->pages = selected;
            save->fontSize = size;
            save->margin = inset;
            auto& defaults = gSettings->pdfHeadersFooters;
            Str* fields[] = {&defaults.headerLeft, &defaults.headerCenter, &defaults.headerRight,
                             &defaults.footerLeft, &defaults.footerCenter, &defaults.footerRight};
            for (int i = 0; i < dimofi(fields); i++) {
                save->headerFooter[i] = str::Dup(headerFooter[i].text);
                str::ReplaceWithCopy(fields[i], headerFooter[i].text);
            }
            defaults.fontSize = size;
            defaults.margin = inset;
            ScheduleSaveSettings();
        }
        return {};
    }
    PdfPageResize resize;
    if (cmdId == CmdPdfAddMargins) {
        if (!LayoutPoints(left.text, resize.left) || !LayoutPoints(top.text, resize.top) ||
            !LayoutPoints(right.text, resize.right) || !LayoutPoints(bottom.text, resize.bottom) ||
            resize.left + resize.top + resize.right + resize.bottom == 0) {
            return Tr("Check margins. At least one must be positive.");
        }
    } else if (!ParsePdfLayoutSize(paper.text, booklet || orientation.sel == 1, resize.size)) {
        return Tr("Invalid paper size.");
    }
    if (impose) {
        PdfSheetLayout sheet;
        sheet.size = resize.size;
        sheet.autoRotate = !booklet && rotation.sel == 0;
        int perSheet = booklet ? 2 : ParseInt(count.choices[count.sel]);
        if (!LayoutPoints(margin.text, sheet.margin) || !LayoutPoints(gap.text, sheet.gutter) ||
            !SetPdfSheetGrid(sheet, booklet, perSheet)) {
            return Tr("Check the margin and gutter.");
        }
        if (save) {
            save->sheet = sheet;
            PdfSheetCells(sheet, selected, booklet, order.sel == 1, order.sel == (booklet ? 1 : 2), save->cells);
        }
    } else if (save) {
        resize.center = fit.sel == 1;
        save->resize = resize;
        save->pages = selected;
    }
    return {};
}

PdfToolJob* PdfLayoutForm::NewJob(EngineBase* engine, Str src, Str dest) {
    if (!engine || !EngineMupdfIsPdf(engine)) {
        return nullptr;
    }
    auto* job = new PdfLayoutJob();
    if (len(Validate(engine->PageCount(), src, dest, job))) {
        delete job;
        return nullptr;
    }
    InitJob(job, StrL("PdfLayout"), dest, Tr("Couldn't save the PDF."), PdfLayoutTitle(cmdId));
    engine->AddRef();
    job->engine = engine;
    job->src = str::Dup(src);
    if (len(job->revised)) {
        auto* tab = FindTabByFilePath(job->revised);
        if (tab && tab->GetEngine()) {
            job->revision = tab->GetEngine();
            job->revision->AddRef();
        }
    }
    return job;
}

bool PdfOcrLanguageOk(Str language) {
    if (!len(language) || len(language) > 120) {
        return false;
    }
    bool hasCode = false;
    for (int i = 0; i < len(language); i++) {
        char c = language.s[i];
        if (c == '+') {
            if (!hasCode) {
                return false;
            }
            hasCode = false;
        } else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-') {
            hasCode = true;
        } else {
            return false;
        }
    }
    return hasCode;
}

Str DefaultOcrLanguage() {
    Str language = gSettings->ocrLanguage;
    return PdfOcrLanguageOk(language) ? language : StrL("eng");
}

void SetDefaultOcrLanguage(Str language) {
    if (PdfOcrLanguageOk(language) && !str::EqI(gSettings->ocrLanguage, language)) {
        str::ReplaceWithCopy(&gSettings->ocrLanguage, language);
        ScheduleSaveSettings();
    }
}

constexpr Str kUserOcrDataDir = StrL("tessdata");
constexpr Str kOcrDataExtension = StrL(".traineddata");

static void OcrDataDirs(StrVec& dirs) {
    dirs.AppendNonEmpty(GetEnvVariableTemp(StrL("TESSDATA_PREFIX")));
    dirs.AppendNonEmpty(GetPathInAppDataDirTemp(kUserOcrDataDir));
#if OS_LINUX
    dirs.Append(StrL("/usr/share/tesseract-ocr/5/tessdata"));
    dirs.Append(StrL("/usr/share/tessdata"));
#elif OS_DARWIN
    dirs.Append(StrL("/opt/homebrew/share/tessdata"));
    dirs.Append(StrL("/usr/local/share/tessdata"));
#endif
}

TempStr PdfOcrDataDirTemp(Str language) {
    if (!PdfOcrLanguageOk(language)) {
        return {};
    }
    StrVec codes;
    Split(&codes, language, StrL("+"));
    StrVec dirs;
    OcrDataDirs(dirs);
    for (Str dir : dirs) {
        bool found = true;
        for (Str code : codes) {
            if (!file::Exists(path::JoinTemp(dir, str::JoinTemp(code, kOcrDataExtension)))) {
                found = false;
                break;
            }
        }
        if (found) {
            return str::DupTemp(dir);
        }
    }
    return {};
}

#if !OS_WASM
struct OcrBackendInfo {
    OcrBackend backend;
    Str code;
    Str label;
};

static constexpr OcrBackendInfo kOcrBackends[] = {
    {OcrBackend::Auto, StrL("auto"), StrL("Automatic")},
    {OcrBackend::Tesseract, StrL("tesseract"), StrL("Tesseract")},
    {OcrBackend::Windows, StrL("windows"), StrL("Windows OCR")},
    {OcrBackend::Mac, StrL("mac"), StrL("Apple Vision")},
    {OcrBackend::RapidOcr, StrL("rapidocr"), StrL("RapidOCR")},
    {OcrBackend::PaddleOcr, StrL("paddleocr"), StrL("PaddleOCR")},
};

static const OcrBackendInfo& OcrBackendFor(OcrBackend backend) {
    for (auto& info : kOcrBackends) {
        if (info.backend == backend) {
            return info;
        }
    }
    return kOcrBackends[0];
}

static Str OcrBackendLabel(OcrBackend backend) {
    return backend == OcrBackend::Auto ? Tr("Automatic") : OcrBackendFor(backend).label;
}

static OcrBackend PreferredOcr() {
    Str pref = gSettings->ocrEngine;
    for (auto& info : kOcrBackends) {
        if (str::EqI(pref, info.code)) {
            return info.backend;
        }
    }
    return OcrBackend::Auto;
}

static bool AllowExternalOcr() {
    return HasPermission(Perm::DiskAccess | Perm::InternetAccess);
}

static bool ShowOcrBackend(OcrBackend backend) {
    if (IsExternalOcr(backend)) {
        return AllowExternalOcr() && len(ExternalOcrPathTemp(backend));
    }
    if (backend == OcrBackend::Windows) {
        return OS_WIN;
    }
    if (backend == OcrBackend::Mac) {
        return OS_DARWIN;
    }
    return true;
}
#endif

void StartOcrDiscovery() {
#if !OS_WASM
    if (AllowExternalOcr()) {
        DetectExternalOcr();
    }
#endif
}

void StopOcrDiscovery() {
#if !OS_WASM
    StopExternalOcrDetection();
#endif
}

Str SelectedOcrEngine() {
#if OS_WASM
    return {};
#else
    return OcrBackendFor(PreferredOcr()).code;
#endif
}

void SetOcrEngine(Str code) {
#if !OS_WASM
    for (auto& info : kOcrBackends) {
        if (str::Eq(code, info.code) && ShowOcrBackend(info.backend) && !str::Eq(gSettings->ocrEngine, code)) {
            str::ReplaceWithCopy(&gSettings->ocrEngine, code);
            ScheduleSaveSettings();
            return;
        }
    }
#endif
}

void ListOcrEngines(StrVec& codes, StrVec& labels) {
#if !OS_WASM
    for (auto& info : kOcrBackends) {
        if (ShowOcrBackend(info.backend)) {
            codes.Append(info.code);
            labels.Append(OcrBackendLabel(info.backend));
        }
    }
#endif
}

void ListOcrLanguages(StrVec& codes, StrVec& labels) {
#if !OS_WASM
    auto backend = PreferredOcr();
    if (IsExternalOcr(backend)) {
        if (ShowOcrBackend(backend)) {
            ListExternalOcrLanguages(backend, codes, labels);
        }
        return;
    }
#if OS_WIN
    if (backend == OcrBackend::Auto || backend == OcrBackend::Windows) {
        ListWindowsOcrLanguages(codes, labels);
    }
#elif OS_DARWIN
    if (backend == OcrBackend::Auto || backend == OcrBackend::Mac) {
        ListMacOcrLanguages(codes, labels);
    }
#endif
    if (backend != OcrBackend::Auto && backend != OcrBackend::Tesseract) {
        return;
    }
    StrVec dirs;
    OcrDataDirs(dirs);
    StrVec tessCodes;
    for (Str path : dirs) {
        for (auto* entry : DirIter(path)) {
            bool trainedData =
                OS_WIN ? str::EndsWithI(entry->name, kOcrDataExtension) : str::EndsWith(entry->name, kOcrDataExtension);
            if (!trainedData) {
                continue;
            }
            Str code(entry->name.s, len(entry->name) - len(kOcrDataExtension));
            if (PdfOcrLanguageOk(code) && !str::Contains(code, StrL("+")) && !str::EqI(code, StrL("osd")) &&
                file::Exists(entry->filePath) && tessCodes.FindI(code) < 0 && codes.FindI(code) < 0) {
                tessCodes.Append(code);
            }
        }
    }
    Sort(&tessCodes);
    for (Str code : tessCodes) {
        codes.Append(code);
        labels.Append(code);
    }
#endif
}

#if !OS_WASM
static void AppendOcrSetupLine(str::Builder& text, Str line) {
    text.Append(line);
    text.AppendChar('\n');
}

static void AppendTessSetup(str::Builder& text, Str language, Str dataDir) {
    text.AppendChar('\n');
    AppendOcrSetupLine(text, len(dataDir) ? fmt(Tr("Tesseract model files found in %s").s, dataDir)
                                          : Tr("Tesseract could not find all requested model files in one folder."));
    AppendOcrSetupLine(text, Tr("Tesseract search folders, in order"));
    StrVec dirs;
    OcrDataDirs(dirs);
    for (Str dir : dirs) {
        AppendOcrSetupLine(text, fmt("  %s", dir));
    }
    if (!len(dataDir)) {
        AppendOcrSetupLine(text, Tr("Requested Tesseract model files"));
        StrVec codes;
        Split(&codes, language, StrL("+"));
        for (Str code : codes) {
            AppendOcrSetupLine(text, fmt("  %s%s", code, kOcrDataExtension));
        }
    }
    text.AppendChar('\n');
    AppendOcrSetupLine(text, Tr("Download the .traineddata files for the languages you need."));
    AppendOcrSetupLine(text, StrL("https://github.com/tesseract-ocr/tessdata_fast"));
    TempStr userDir = GetPathInAppDataDirTemp(kUserOcrDataDir);
    if (len(userDir)) {
        AppendOcrSetupLine(text, Tr("Create this folder if needed and put the files in it."));
        AppendOcrSetupLine(text, fmt("  %s", userDir));
    }
    AppendOcrSetupLine(text, Tr("Set TESSDATA_PREFIX to use another folder."));
    AppendOcrSetupLine(text, Tr("Restart SumatraPDF after changing TESSDATA_PREFIX."));
    AppendOcrSetupLine(text, Tr("Put all model files for a combined language in the same folder."));
    AppendOcrSetupLine(text, Tr("Reopen Choose OCR Language to select an installed model."));
}
#endif

TempStr OcrLanguageSetupTemp(Str language) {
#if OS_WASM
    return {};
#else
    if (!PdfOcrLanguageOk(language)) {
        language = DefaultOcrLanguage();
    }
    auto backend = PreferredOcr();
    str::Builder text;
    AppendOcrSetupLine(text, fmt(Tr("Selected OCR engine: %s").s, OcrBackendLabel(backend)));
    AppendOcrSetupLine(text, fmt(Tr("Requested OCR language: %s").s, language));
    if (IsExternalOcr(backend)) {
        TempStr python = ExternalOcrPathTemp(backend);
        if (len(python) && AllowExternalOcr()) {
            AppendOcrSetupLine(text, fmt(Tr("Python installation: %s").s, python));
            if (ExternalOcrSupports(backend, language)) {
                AppendOcrSetupLine(text, Tr("The selected engine supports this language."));
            } else {
                AppendOcrSetupLine(text, Tr("Use Choose OCR Language to select a language for this engine."));
            }
        } else {
            AppendOcrSetupLine(text, Tr("The selected OCR engine is unavailable."));
        }
        Str command = backend == OcrBackend::RapidOcr ? StrL("pip install rapidocr onnxruntime")
                                                      : StrL("pip install paddleocr paddlepaddle");
        AppendOcrSetupLine(text, Tr("Install the OCR packages in a Python environment on PATH."));
        AppendOcrSetupLine(text, command);
        AppendOcrSetupLine(text, Tr("Restart SumatraPDF after changing the Python installation."));
        return ToStrTemp(text);
    }
    auto native = OcrBackend::Auto;
    bool nativeHasLanguage = false;
#if OS_WIN
    native = OcrBackend::Windows;
    if (backend == OcrBackend::Auto || backend == native) {
        nativeHasLanguage = WindowsOcrHasLanguage(language);
    }
#elif OS_DARWIN
    native = OcrBackend::Mac;
    if (backend == OcrBackend::Auto || backend == native) {
        AutoDelete probe(NewMacOcr(language));
        nativeHasLanguage = probe.o != nullptr;
    }
#endif
    bool useNative = native != OcrBackend::Auto && (backend == OcrBackend::Auto || backend == native);
    bool useTess = backend == OcrBackend::Auto || backend == OcrBackend::Tesseract;
    if (backend == OcrBackend::Auto) {
        Str policy = useNative ? fmt(Tr("Automatic OCR tries %s first, then Tesseract.").s, OcrBackendLabel(native))
                               : Tr("Automatic OCR uses Tesseract on this platform.");
        AppendOcrSetupLine(text, policy);
    }
    if (nativeHasLanguage) {
        AppendOcrSetupLine(text, fmt(Tr("%s is available for this language.").s, OcrBackendLabel(native)));
    } else if (useNative) {
        AppendOcrSetupLine(text, fmt(Tr("%s is unavailable for this language.").s, OcrBackendLabel(native)));
    } else if (!useTess) {
        AppendOcrSetupLine(text, Tr("The selected engine is unavailable on this platform."));
    }

    if (useNative) {
        text.AppendChar('\n');
#if OS_WIN
        AppendOcrSetupLine(text, Tr("Windows OCR uses the OCR features installed with Windows languages."));
        AppendOcrSetupLine(text, Tr("Open Time & language in Windows Settings to add a language."));
        AppendOcrSetupLine(text, Tr("Install its optional OCR feature when available."));
        AppendOcrSetupLine(text, StrL("https://learn.microsoft.com/windows-hardware/manufacture/desktop/"
                                      "features-on-demand-language-fod#ocr"));
#elif OS_DARWIN
        AppendOcrSetupLine(text, Tr("Apple Vision uses the recognition languages included with macOS."));
        AppendOcrSetupLine(text, Tr("Use Tesseract for additional languages."));
#endif
    }
    if (useTess || !nativeHasLanguage) {
        if (!useTess) {
            AppendOcrSetupLine(text, Tr("To use Tesseract, set OcrEngine to tesseract or auto in Advanced Settings."));
        }
        AppendTessSetup(text, language, PdfOcrDataDirTemp(language));
    }
    return ToStrTemp(text);
#endif
}

#if !OS_WASM

static TempStr OcrSetupErrorTemp(Str message, Str language) {
    auto link = fmt("[%s](CmdOcrLanguageSetup language: %s)", Tr("OCR language setup"), language);
    return str::JoinTemp(message, StrL(" "), link);
}

static void SetOcrSetupFailure(PdfToolJob& job, Str message, Str language) {
    str::ReplaceWithCopy(&job.failMsg, OcrSetupErrorTemp(message, language));
    job.fail = PdfToolFail::Notification;
}

TempStr ConfigureOcr(OcrBackend backend, Str language, OcrEngine& ocr) {
    ocr.language = language;
    ocr.backend = backend;
    if (IsExternalOcr(backend)) {
        if (AllowExternalOcr()) {
            ocr.native = NewExternalOcr(backend, language);
        }
        if (!ocr.native) {
            return fmt(Tr("%s is unavailable for %s.").s, OcrBackendLabel(backend), language);
        }
        logf("OCR engine: %s\n", OcrBackendFor(backend).code);
        return {};
    }
#if OS_WIN
    if (backend == OcrBackend::Auto || backend == OcrBackend::Windows) {
        ocr.native = NewWindowsOcr(language);
        if (ocr.native) {
            logf("OCR engine: windows\n");
            return {};
        }
    }
#elif OS_DARWIN
    if (backend == OcrBackend::Auto || backend == OcrBackend::Mac) {
        ocr.native = NewMacOcr(language);
        if (ocr.native) {
            logf("OCR engine: mac\n");
            return {};
        }
    }
#endif
    if (backend == OcrBackend::Windows) {
        return fmt(Tr("Windows OCR is unavailable for %s.").s, language);
    }
    if (backend == OcrBackend::Mac) {
        return fmt(Tr("macOS OCR is unavailable for %s.").s, language);
    }
    auto data = PdfOcrDataDirTemp(language);
    if (!len(data)) {
        return fmt(Tr("Tesseract language data for %s was not found.").s, language);
    }
    ocr.dataDir = data;
    logf("OCR engine: tesseract\n");
    return {};
}

static float OcrRenderDpi(EngineBase* engine, RectF rect, const OcrEngine& ocr) {
    float side = std::max(rect.dx, rect.dy);
    float zoom = SaveSelectionZoom(engine, kSaveSelectionDefaultDpi);
    float scale = std::min(1.f, ocr.MaxSide() / (side * zoom));
    return std::max(1.f, floorf(kSaveSelectionDefaultDpi * scale));
}

static Kind kNotifScanRegion = "scanSelectedRegion";
static u64 gLatestScanRegion = 0;
// the last recognized region text, for CmdShowScannedRegionText; it belongs to
// the window it was recognized in
static Str gScanRegionText;
static u64 gScanRegionWindowId = 0;

struct ScanRegion {
    RectF rect;
    int pageNo;
    int rotation;
};

struct ScanRegionJob {
    MainWindow* win = nullptr;
    u64 windowId = 0;
    u64 requestId = 0;
    EngineBase* engine = nullptr;
    Vec<ScanRegion> regions;
    OcrBackend backend = OcrBackend::Auto;
    Str language;
    Str text;
    Str error;
    bool failed = false;

    ~ScanRegionJob() {
        SafeEngineRelease(&engine);
        str::Free(language);
        str::Free(text);
        str::Free(error);
    }
};

static void FinishScanRegion(ScanRegionJob* job) {
    defer {
        delete job;
    };
    auto* win = job->win;
    if (!IsMainWindowValidAndNotClosing(win) || win->lifetimeId != job->windowId) {
        return;
    }
    if (job->requestId != gLatestScanRegion) {
        return;
    }
    RemoveNotificationsForGroup(win, kNotifScanRegion);
    if (len(job->error)) {
        ShowWarningNotification(win, job->error, kNotif5SecsTimeOut);
        return;
    }
    if (job->failed || !len(job->text)) {
        auto msg = job->failed ? Tr("Couldn't recognize text in the selection.") : Tr("No text was recognized.");
        ShowWarningNotification(win, msg, kNotif5SecsTimeOut);
        return;
    }
    str::ReplaceWithCopy(&gScanRegionText, job->text);
    gScanRegionWindowId = job->windowId;
    // #6668: the text can be long; View shows it in a scrollable window to
    // read, or to copy just a part of it
    TempStr view = fmt("[%s](CmdShowScannedRegionText)", Tr("View"));
#ifdef SUMATRA_NG
    CopyTextToClipboard(win, job->text);
#else
    if (!CopyTextToClipboard(job->text)) {
        auto msg = str::JoinTemp(Tr("Couldn't copy the recognized text."), StrL(" "), view);
        ShowWarningNotification(win, msg, kNotif5SecsTimeOut);
        return;
    }
#endif
    NotificationCreateArgs args;
    args.win = win;
    args.msg = str::JoinTemp(Tr("Recognized text copied to clipboard."), StrL(" "), view);
    args.timeoutMs = kNotif5SecsTimeOut;
    ShowNotification(args);
}

static void RunScanRegion(ScanRegionJob* job) {
    OcrEngine ocr;
    auto error = ConfigureOcr(job->backend, job->language, ocr);
    if (len(error)) {
        job->error = str::Dup(OcrSetupErrorTemp(error, job->language));
        uitask::Post(MkFunc0(FinishScanRegion, job), "FinishScanRegion");
        return;
    }
    str::Builder result;
    for (const ScanRegion& region : job->regions) {
        float dpi = OcrRenderDpi(job->engine, region.rect, ocr);
        Pixmap* px = RenderSelectionPixmap(job->engine, region.rotation, region.pageNo, region.rect, dpi);
        Str text;
        bool ok = RecognizeScanText(px, ocr, text);
        FreePixmap(px);
        if (!ok) {
            job->failed = true;
            break;
        }
        if (len(text)) {
            if (len(ToStr(result))) {
                result.Append(StrL("\n\n"));
            }
            result.Append(text);
        }
        str::Free(text);
    }
    job->text = str::Dup(ToStr(result));
    uitask::Post(MkFunc0(FinishScanRegion, job), "FinishScanRegion");
}
#endif

#if OS_WASM
TempStr ConfigureOcr(OcrBackend backend, Str language, OcrEngine& ocr) {
    ocr.language = language;
    ocr.backend = backend;
    return str::DupTemp(StrL("OCR isn't available in the browser."));
}
#endif

void CopyScannedRegionText(MainWindow* win, Str language) {
#if !OS_WASM
    if (!win || !HasPermission(Perm::CopySelection) || !IsDrawnRectSelection(win)) {
        return;
    }
    auto* tab = win->CurrentTab();
    auto* dm = tab ? tab->AsFixed() : nullptr;
    auto* engine = dm ? dm->GetEngine() : nullptr;
    if (!engine || (!gDisableDocumentRestrictions && !engine->allowsCopyingText) || !tab->selectionOnPage) {
        return;
    }
    if (!len(language)) {
        language = DefaultOcrLanguage();
    }
    if (!PdfOcrLanguageOk(language)) {
        ShowWarningNotification(win, Tr("Enter an OCR language code such as eng or eng+deu."), kNotif5SecsTimeOut);
        return;
    }
    auto* job = new ScanRegionJob();
    job->win = win;
    job->windowId = win->lifetimeId;
    job->engine = engine;
    job->backend = PreferredOcr();
    engine->AddRef();
    job->language = str::Dup(language);
    for (const SelectionOnPage& sel : *tab->selectionOnPage) {
        if (!sel.rect.IsEmpty()) {
            VecAppend(job->regions, ScanRegion{sel.rect, sel.pageNo, dm->PageRotation(sel.pageNo)});
        }
    }
    if (len(job->regions) == 0) {
        delete job;
        return;
    }
    job->requestId = ++gLatestScanRegion;
    NotificationCreateArgs args;
    args.win = win;
    args.msg = Tr("Recognizing text...");
    args.groupId = kNotifScanRegion;
    args.timeoutMs = kNotif5SecsTimeOut;
    ShowNotification(args);
    RunAsync(MkFunc0(RunScanRegion, job), StrL("RecognizeScanRegion"));
#endif
}

bool HasScannedRegionText(MainWindow* win) {
#if !OS_WASM
    return win && len(gScanRegionText) > 0 && win->lifetimeId == gScanRegionWindowId;
#else
    return false;
#endif
}

void ShowScannedRegionText(MainWindow* win) {
#if !OS_WASM
    if (!HasScannedRegionText(win) || !HasPermission(Perm::CopySelection)) {
        return;
    }
    ShowSelectedTextWindow(win, TrN("Recognized Text"), gScanRegionText);
#endif
}

const OcrBatchReport* GetOcrBatchReport(WindowTab* tab) {
    if (!tab || !tab->ocrBatchReport) {
        return nullptr;
    }
    auto* report = tab->ocrBatchReport;
    auto* engine = tab->GetEngine();
    return engine && engine == report->engine && engine->TextCacheRevision() == report->revision ? report : nullptr;
}

Str OcrPageStatusLabelKey(OcrPageStatus status) {
    switch (status) {
        case OcrPageStatus::Recognized:
            return TrN("Recognized");
        case OcrPageStatus::Existing:
            return TrN("Already selectable");
        case OcrPageStatus::Empty:
            return TrN("No text found");
        case OcrPageStatus::Failed:
            return TrN("Failed");
        case OcrPageStatus::Pending:
            return TrN("Not processed");
        default:
            return {};
    }
}

TempStr OcrReportRangeTemp(const OcrBatchReport& report, OcrPageStatus status) {
    Vec<int> pages;
    for (int i = 0; i < len(report.pages); ++i) {
        if (report.pages[i] == status) {
            VecAppend(pages, i + 1);
        }
    }
    return FormatPageRangeTemp(pages);
}

TempStr OcrRetryRangeTemp(const OcrBatchReport& report) {
    Vec<int> pages;
    for (int i = 0; i < len(report.pages); ++i) {
        auto status = report.pages[i];
        if (status == OcrPageStatus::Empty || status == OcrPageStatus::Failed || status == OcrPageStatus::Pending) {
            VecAppend(pages, i + 1);
        }
    }
    return FormatPageRangeTemp(pages);
}

#if !OS_WASM
static Kind kNotifPageOcr = "pageOcr";

static bool CanPersistPageOcr(EngineBase* engine) {
    bool testingAllowsCache = gForTesting && len(GetEnvVariableTemp(StrL("SUMATRA_TEST_OCR_CACHE")));
    return (!gForTesting || testingAllowsCache) && CanAccessDisk() && HasPermission(Perm::SavePreferences) &&
           gSettings->rememberOpenedFiles && gSettings->rememberStatePerDocument && len(engine->FilePath()) &&
           !engine->isPasswordProtected && !EngineMupdfIsEncrypted(engine);
}

enum class PageOcrRequest {
    Manual,
    Automatic,
};

struct PageOcrJob {
    MainWindow* win = nullptr;
    EngineBase* engine = nullptr;
    u64 windowId = 0;
    u64 tabId = 0;
    u64 textRevision = 0;
    Vec<int> pages;
    Vec<int> rotations;
    Vec<OcrPageStatus> outcomes;
    AtomicInt cancelled = 0;
    int added = 0;
    int failed = 0;
    bool changedExistingText = false;
    bool canPersist = false;
    bool languageUnavailable = false;
    OcrBackend backend = OcrBackend::Auto;
    OcrPageMode mode = OcrPageMode::Add;
    PageOcrRequest request = PageOcrRequest::Manual;
    Str language;
    Str status;

    ~PageOcrJob() {
        SafeEngineRelease(&engine);
        str::Free(language);
        str::Free(status);
    }
};

static Vec<PageOcrJob*> gPageOcrJobs;

static MainWindow* PageOcrWindow(PageOcrJob* job) {
    auto* win = job->win;
    return IsMainWindowValidAndNotClosing(win) && win->lifetimeId == job->windowId ? win : nullptr;
}

static void OnOcrNotifClosed(PageOcrJob* job, NotificationClosedEvent* ev) {
    AtomicIntSet(&job->cancelled, 1);
    RemoveNotification(ev->wnd);
}

struct PageOcrProgress {
    PageOcrJob* job;
    int done;
};

static void ShowPageOcrProgress(PageOcrProgress* progress) {
    AutoDelete cleanup(progress);
    auto* job = progress->job;
    auto* win = PageOcrWindow(job);
    if (!win) {
        AtomicIntSet(&job->cancelled, 1);
        return;
    }
    bool open = false;
    for (auto* tab : win->Tabs()) {
        open |= tab->GetEngine() == job->engine;
    }
    if (!open) {
        AtomicIntSet(&job->cancelled, 1);
        return;
    }
    if (job->request == PageOcrRequest::Automatic) {
        return;
    }
    if (auto* note = GetNotificationForGroup(win, kNotifPageOcr)) {
        int total = len(job->pages);
        auto msg = fmt(Tr("Recognizing text on page %d of %d…").s, progress->done, total);
        auto cancel = fmt("[%s](CmdCancelPageOcr)", Tr("Cancel"));
        UpdateNotificationProgress(note, str::JoinTemp(msg, StrL(" "), cancel), (progress->done - 1) * 100 / total);
    }
}

static bool StoreOcrBatchReport(WindowTab* tab, PageOcrJob* job) {
    if (job->engine->TextCacheRevision() != job->textRevision) {
        return false;
    }
    auto* report = tab->ocrBatchReport;
    bool update = job->mode == OcrPageMode::Redo && GetOcrBatchReport(tab);
    if (!update) {
        if (len(job->pages) < 2) {
            return false;
        }
        auto* next = new OcrBatchReport();
        if (!VecResize(next->pages, job->engine->PageCount())) {
            delete next;
            return false;
        }
        delete report;
        report = next;
        tab->ocrBatchReport = report;
        report->engine = job->engine;
        report->revision = job->textRevision;
    }
    for (int i = 0; i < len(job->pages); ++i) {
        int page = job->pages[i];
        report->pages[page - 1] = job->outcomes[i];
    }
    str::ReplaceWithCopy(&report->message, job->status);
    return true;
}

static void FinishPageOcr(PageOcrJob* job) {
    VecRemove(gPageOcrJobs, job);
    defer {
        delete job;
    };
    logf("PageOcr: recognized=%d cancelled=%d failed=%d\n", job->added, AtomicIntGet(&job->cancelled), job->failed);
    auto* win = PageOcrWindow(job);
    if (!win) {
        return;
    }
    bool automatic = job->request == PageOcrRequest::Automatic;
    bool cancelled = AtomicIntGet(&job->cancelled) != 0;
    if (!automatic) {
        RemoveNotificationsForGroup(win, kNotifPageOcr);
    }
    bool hasReport = false;
    for (auto* tab : win->Tabs()) {
        if (tab->lifetimeId == job->tabId && tab->GetEngine() == job->engine) {
            if (!automatic) {
                hasReport = StoreOcrBatchReport(tab, job);
            } else if (!cancelled && tab->autoOcr && tab->autoOcrRevision == job->textRevision) {
                int idx = job->pages[0] - 1;
                if (idx < len(tab->autoOcrAttempted)) {
                    tab->autoOcrAttempted[idx] = true;
                }
                if (job->languageUnavailable) {
                    tab->autoOcr = false;
                }
            }
            break;
        }
    }
    auto* current = win->CurrentTab();
    auto* dm = win->AsFixed();
    if (!current || current->lifetimeId != job->tabId || !dm || dm->GetEngine() != job->engine) {
        ScheduleAutoOcr(win, dm);
        return;
    }
    if (job->added) {
        if (job->changedExistingText && len(dm->textSelection->result)) {
            DeleteOldSelectionInfo(win, true);
        }
        RefreshFindAfterTextChange(win);
        if (job->engine->isImageCollection) {
            ToolbarUpdateStateForWindow(win, true);
        }
        win->RedrawCanvas();
    }
    if (automatic) {
        if (job->languageUnavailable && !cancelled) {
            ToolbarUpdateStateForWindow(win, false);
            ShowWarningNotification(win, OcrSetupErrorTemp(job->status, job->language), kNotif5SecsTimeOut);
        }
        ScheduleAutoOcr(win, dm);
        return;
    }
    Str message;
    bool warn = false;
    if (AtomicIntGet(&job->cancelled)) {
        message = fmt(Tr("OCR stopped. Pages recognized: %d").s, job->added);
    } else if (len(job->status)) {
        message = job->languageUnavailable ? OcrSetupErrorTemp(job->status, job->language) : job->status;
        warn = job->languageUnavailable;
    } else if (job->failed) {
        warn = true;
        message = len(job->pages) == 1 ? Tr("Couldn't recognize text on this page.")
                                       : fmt(Tr("Pages recognized: %d. Pages that couldn't be recognized: %d.").s,
                                             job->added, job->failed);
    } else if (job->added) {
        message = fmt(Tr("Pages recognized: %d").s, job->added);
    } else {
        message = Tr("No new text was recognized.");
    }
    if (hasReport) {
        message = str::JoinTemp(message, StrL(" "), fmt("[%s](CmdShowOcrResults)", Tr("View results")));
    }
    if (warn) {
        ShowWarningNotification(win, message, kNotif5SecsTimeOut);
    } else {
        ShowTemporaryNotification(win, message, kNotif5SecsTimeOut);
    }
    ScheduleAutoOcr(win, dm);
}

static PointF OcrPixelOrigin(EngineBase* engine, RectF bounds) {
    // Match the pixel origin rounded by MuPDF's page renderer.
    constexpr float kPixelRoundTolerance = 0.001f;
    PointF origin(floorf(bounds.x + kPixelRoundTolerance), floorf(bounds.y + kPixelRoundTolerance));
    if (engine->isImageCollection) {
        Point pixel = ToRect(bounds).TL();
        return {(float)pixel.x, (float)pixel.y};
    }
    return origin;
}

// The temporary OCR layer uses points relative to the rendered bitmap.
static void AlignPageOcr(EngineBase* engine, int pageNo, int rotation, RectF page, float dpi, PageText& result) {
    float zoom = SaveSelectionZoom(engine, dpi);
    PointF origin = OcrPixelOrigin(engine, engine->Transform(page, pageNo, zoom, rotation));
    auto inverse = [&](PointF p) { return engine->Transform(p, pageNo, zoom, rotation, true); };
    PointF offset = inverse(origin);
    PointF xAxis = inverse({origin.x + dpi, origin.y});
    PointF yAxis = inverse({origin.x, origin.y + dpi});
    constexpr float kPtsPerInch = 72.f;
    auto map = [&](PointF p) {
        return PointF(offset.x + ((xAxis.x - offset.x) * p.x + (yAxis.x - offset.x) * p.y) / kPtsPerInch,
                      offset.y + ((xAxis.y - offset.y) * p.x + (yAxis.y - offset.y) * p.y) / kPtsPerInch);
    };
    bool hasQuads = result.quads != nullptr;
    if (!hasQuads && rotation != 0) {
        result.quads = AllocArray<QuadF>(result.nCodepoints);
    }
    for (int i = 0; i < result.nCodepoints; i++) {
        Rect& rect = result.coords[i];
        QuadF quad{};
        if (hasQuads) {
            quad = result.quads[i];
        } else if (!rect.IsEmpty()) {
            auto r = ToRectF(rect);
            quad = {{r.x, r.y}, {r.Right(), r.y}, {r.x, r.Bottom()}, {r.Right(), r.Bottom()}};
        }
        if (!quad.IsEmpty()) {
            quad = {map(quad.ul), map(quad.ur), map(quad.ll), map(quad.lr)};
            float left = std::min({quad.ul.x, quad.ur.x, quad.ll.x, quad.lr.x});
            float top = std::min({quad.ul.y, quad.ur.y, quad.ll.y, quad.lr.y});
            float right = std::max({quad.ul.x, quad.ur.x, quad.ll.x, quad.lr.x});
            float bottom = std::max({quad.ul.y, quad.ur.y, quad.ll.y, quad.lr.y});
            rect = Rect::FromXY((int)floorf(left), (int)floorf(top), (int)ceilf(right), (int)ceilf(bottom));
        }
        if (result.quads) {
            result.quads[i] = quad;
        }
    }
}

struct OcrPageInput {
    PageText source;
    RectF area;
};

static OcrPageInput GetOcrPageInput(EngineBase* engine, int pageNo) {
    PageText source = engine->OcrSourceText(pageNo);
    RectF area = len(source.text) ? EngineMupdfScanArea(engine, pageNo) : engine->PageMediabox(pageNo);
    return {source, area};
}

static void MaskOcrSourceText(Pixmap* px, EngineBase* engine, int pageNo, int rotation, const OcrPageInput& input) {
    float zoom = SaveSelectionZoom(engine, px->xres);
    PointF origin = OcrPixelOrigin(engine, engine->Transform(input.area, pageNo, zoom, rotation));
    for (int i = 0; i < input.source.nCodepoints; ++i) {
        Rect rect = input.source.coords[i];
        if (rect.IsEmpty()) {
            continue;
        }
        RectF pixels = engine->Transform(ToRectF(rect), pageNo, zoom, rotation);
        // Account for rounded glyph boxes and antialiasing at their edges.
        constexpr int kGlyphPadding = 2;
        int left = std::clamp((int)floorf(pixels.x - origin.x) - kGlyphPadding, 0, px->width);
        int right = std::clamp((int)ceilf(pixels.Right() - origin.x) + kGlyphPadding, 0, px->width);
        int top = std::clamp((int)floorf(pixels.y - origin.y) - kGlyphPadding, 0, px->height);
        int bottom = std::clamp((int)ceilf(pixels.Bottom() - origin.y) + kGlyphPadding, 0, px->height);
        if (right <= left) {
            continue;
        }
        for (int y = top; y < bottom; y++) {
            memset(px->data + (size_t)y * px->stride + 4 * left, 255, 4 * (right - left));
        }
    }
}

struct OcrTextLine {
    Str text;
    int start;
    int count;
    RectF bounds;
};

static bool CollectOcrLines(EngineBase* engine, int pageNo, int rotation, const PageText& page,
                            Vec<OcrTextLine>& lines) {
    int byte = 0;
    int firstByte = 0;
    int firstGlyph = 0;
    Rect bounds;
    for (int glyph = 0; glyph < page.nCodepoints && byte < len(page.text); ++glyph) {
        int end = byte;
        int cp = Utf8CodepointNext(page.text, byte);
        if (cp != '\n') {
            bounds = bounds.Union(page.coords[glyph]);
            end = byte;
            if (glyph + 1 < page.nCodepoints) {
                continue;
            }
        }
        if (end > firstByte) {
            int count = glyph - firstGlyph + (cp != '\n' ? 1 : 0);
            auto display = engine->Transform(ToRectF(bounds), pageNo, 1, rotation);
            if (!VecAppend(lines,
                           OcrTextLine{Str(page.text.s + firstByte, end - firstByte), firstGlyph, count, display})) {
                return false;
            }
        }
        firstByte = byte;
        firstGlyph = glyph + 1;
        bounds = {};
    }
    return true;
}

// Interleave the two sets of lines while preserving their own reading order.
static bool CombineOcrText(EngineBase* engine, int pageNo, int rotation, const PageText& source, PageText& scan) {
    Vec<OcrTextLine> native;
    Vec<OcrTextLine> ocr;
    if (!CollectOcrLines(engine, pageNo, rotation, source, native) ||
        !CollectOcrLines(engine, pageNo, rotation, scan, ocr)) {
        return false;
    }
    str::Builder text;
    Vec<Rect> coords;
    Vec<QuadF> quads;
    bool hasQuads = source.quads || scan.quads;
    int i = 0;
    int j = 0;
    while (i < len(native) || j < len(ocr)) {
        bool useNative = j == len(ocr);
        if (!useNative && i < len(native)) {
            RectF a = native[i].bounds;
            RectF b = ocr[j].bounds;
            float dy = (a.y + a.dy * 0.5f) - (b.y + b.dy * 0.5f);
            useNative = fabsf(dy) < std::min(a.dy, b.dy) * 0.5f ? a.x <= b.x : dy <= 0;
        }
        const auto& line = useNative ? native[i++] : ocr[j++];
        const auto& page = useNative ? source : scan;
        if (!text.Append(line.text) || !text.AppendChar('\n') ||
            !VecAppendN(coords, page.coords + line.start, line.count) || !VecAppend(coords, Rect{})) {
            return false;
        }
        if (hasQuads) {
            auto* dst = VecAppendBlanks(quads, line.count + 1);
            if (!dst) {
                return false;
            }
            memset(dst, 0, sizeof(QuadF) * (line.count + 1));
            if (page.quads) {
                memcpy(dst, page.quads + line.start, sizeof(QuadF) * line.count);
            }
        }
    }
    FreePageText(&scan);
    scan.nCodepoints = len(coords);
    scan.text = text.TakeStr();
    scan.coords = VecTake(coords);
    scan.quads = VecTake(quads);
    return true;
}

enum class PageOcrResult {
    Unchanged,
    Cached,
    Failed
};

static bool ReadOcrPage(EngineBase* engine, int pageNo, int rotation, const OcrPageInput& input, const OcrEngine& ocr,
                        OcrPageMode mode, AtomicInt* cancelled, Str cacheIdentity, PageText& result) {
    float dpi = OcrRenderDpi(engine, input.area, ocr);
    auto* px = RenderSelectionPixmap(engine, rotation, pageNo, input.area, dpi);
    if (!px) {
        return false;
    }
    MaskOcrSourceText(px, engine, pageNo, rotation, input);
    TempStr cachePath = OcrCachePathTemp(cacheIdentity, *px, pageNo);
    bool hit = mode != OcrPageMode::Redo && ReadOcrCache(cachePath, result);
    if (hit) {
        logf("PageOcr: disk cache hit for page %d\n", pageNo);
    }
    bool ok = hit || RecognizePageBitmap(px, ocr, result, cancelled);
    FreePixmap(px);
    if (!hit && ok && (result.nCodepoints || mode != OcrPageMode::Redo) && !(cancelled && AtomicIntGet(cancelled))) {
        WriteOcrCache(cachePath, result);
    }
    if (ok && result.nCodepoints && !(cancelled && AtomicIntGet(cancelled))) {
        AlignPageOcr(engine, pageNo, rotation, input.area, dpi, result);
        return !len(input.source.text) || CombineOcrText(engine, pageNo, rotation, input.source, result);
    }
    return ok;
}

static PageOcrResult CachePageOcr(EngineBase* engine, int pageNo, int rotation, u64 revision, const OcrPageInput& input,
                                  const OcrEngine& ocr, OcrPageMode mode, AtomicInt* cancelled, Str cacheIdentity) {
    PageText result;
    bool ok = ReadOcrPage(engine, pageNo, rotation, input, ocr, mode, cancelled, cacheIdentity, result);
    bool cached = ok && result.nCodepoints && !(cancelled && AtomicIntGet(cancelled)) &&
                  engine->CacheOcrPageText(pageNo, revision, input.source, &result, mode);
    FreePageText(&result);
    if (!ok) {
        return PageOcrResult::Failed;
    }
    return cached ? PageOcrResult::Cached : PageOcrResult::Unchanged;
}

struct SearchOcr {
    EngineBase* engine = nullptr;
    u64 revision = 0;
    int rotation = 0;
    OcrBackend backend = OcrBackend::Auto;
    OcrEngine ocr;
    Vec<bool> visited;
    Str language;
    Str dataDir;
    Str cacheIdentity;
    Str error;
    bool ready = false;
    bool canPersist = false;

    ~SearchOcr() {
        str::Free(language);
        str::Free(dataDir);
        str::Free(cacheIdentity);
        str::Free(error);
    }
};

#endif

SearchOcr* NewSearchOcr(EngineBase* engine, int rotation) {
#if OS_WASM
    return nullptr;
#else
    auto* session = new SearchOcr();
    session->engine = engine;
    session->revision = engine->TextCacheRevision();
    session->rotation = rotation;
    session->backend = PreferredOcr();
    session->language = str::Dup(DefaultOcrLanguage());
    session->canPersist = CanPersistPageOcr(engine);
    VecResize(session->visited, engine->PageCount());
    return session;
#endif
}

bool SearchOcrPage(SearchOcr* session, int pageNo, bool& changedExistingText) {
#if !OS_WASM
    if (len(session->error) || pageNo < 1 || pageNo > len(session->visited) || session->visited[pageNo - 1]) {
        return false;
    }
    session->visited[pageNo - 1] = true;
    auto* engine = session->engine;
    if (session->revision != engine->TextCacheRevision() || engine->HasOcrText(pageNo)) {
        return false;
    }
    auto input = GetOcrPageInput(engine, pageNo);
    if (input.area.IsEmpty()) {
        return false;
    }
    if (!session->ready) {
        auto error = ConfigureOcr(session->backend, session->language, session->ocr);
        if (len(error)) {
            session->error = str::Dup(OcrSetupErrorTemp(error, session->language));
            return false;
        }
        session->dataDir = str::Dup(session->ocr.dataDir);
        session->ocr.dataDir = session->dataDir;
        if (session->canPersist) {
            session->cacheIdentity = str::Dup(OcrCacheIdentityTemp(session->ocr));
        }
        session->ready = true;
    }
    bool added = CachePageOcr(engine, pageNo, session->rotation, session->revision, input, session->ocr,
                              OcrPageMode::Add, nullptr, session->cacheIdentity) == PageOcrResult::Cached;
    changedExistingText |= added && len(input.source.text) > 0;
    return added;
#else
    return false;
#endif
}

Str SearchOcrError(SearchOcr* session) {
#if !OS_WASM
    return session ? session->error : Str{};
#else
    return {};
#endif
}

void DeleteSearchOcr(SearchOcr* session) {
#if !OS_WASM
    delete session;
#endif
}

#if !OS_WASM
static void RunPageOcr(PageOcrJob* job) {
    OcrEngine ocr;
    bool ready = false;
    TempStr cacheIdentity;
    u64 lastUpdate = 0;
    for (int i = 0; i < len(job->pages) && !AtomicIntGet(&job->cancelled); i++) {
        if (job->engine->TextCacheRevision() != job->textRevision) {
            job->status = str::Dup(Tr("The document changed before OCR finished."));
            break;
        }
        u64 now = GetTickCount64();
        if (now - lastUpdate >= 150) {
            auto* progress = new PageOcrProgress{job, i + 1};
            uitask::Post(MkFunc0(ShowPageOcrProgress, progress), "ShowPageOcrProgress");
            lastUpdate = now;
        }
        int pageNo = job->pages[i];
        bool alreadyRecognized = job->engine->HasOcrText(pageNo);
        if (job->mode != OcrPageMode::Redo && alreadyRecognized) {
            job->outcomes[i] = OcrPageStatus::Existing;
            continue;
        }
        auto input = GetOcrPageInput(job->engine, pageNo);
        if (input.area.IsEmpty()) {
            job->outcomes[i] = len(input.source.text) ? OcrPageStatus::Existing : OcrPageStatus::Empty;
            if (len(job->pages) == 1) {
                job->status = str::Dup(Tr("This page already has selectable text."));
            }
            continue;
        }
        if (!ready) {
            auto error = ConfigureOcr(job->backend, job->language, ocr);
            if (len(error)) {
                job->outcomes[i] = OcrPageStatus::Failed;
                job->status = str::Dup(error);
                job->languageUnavailable = true;
                break;
            }
            if (job->canPersist) {
                cacheIdentity = OcrCacheIdentityTemp(ocr);
            }
            ready = true;
        }
        auto result = CachePageOcr(job->engine, pageNo, job->rotations[i], job->textRevision, input, ocr, job->mode,
                                   &job->cancelled, cacheIdentity);
        if (result == PageOcrResult::Cached) {
            job->outcomes[i] = OcrPageStatus::Recognized;
            job->changedExistingText |= alreadyRecognized || len(input.source.text) > 0;
            if (++job->added == 1) {
                logf("PageOcr: first page recognized in batch of %d\n", len(job->pages));
            }
        }
        if (result != PageOcrResult::Cached && !AtomicIntGet(&job->cancelled)) {
            job->outcomes[i] = result == PageOcrResult::Failed ? OcrPageStatus::Failed : OcrPageStatus::Empty;
        }
        job->failed += result == PageOcrResult::Failed;
    }
    uitask::Post(MkFunc0(FinishPageOcr, job), "FinishPageOcr");
}

struct OcrTextJob : PdfToolJob {
    EngineBase* engine = nullptr;
    Vec<int> pages;
    Vec<int> rotations;
    Str language;
    OcrBackend backend = OcrBackend::Auto;
    u64 revision = 0;
    bool canPersist = false;

    ~OcrTextJob() override {
        SafeEngineRelease(&engine);
        str::Free(language);
    }

    int Run() override;
};

int OcrTextJob::Run() {
    OcrEngine ocr;
    bool ready = false;
    TempStr cacheIdentity;
    str::Builder text;
    for (int i = 0; i < len(pages); ++i) {
        if (AtomicIntGet(&cancelled) || engine->TextCacheRevision() != revision) {
            return 1;
        }
        PostPdfToolJobProgress(this, i);
        int page = pages[i];
        PageText result;
        defer {
            FreePageText(&result);
        };
        Str content = engine->GetTextForPage(page);
        if (!engine->HasOcrText(page)) {
            auto input = GetOcrPageInput(engine, page);
            if (!input.area.IsEmpty()) {
                if (!ready) {
                    auto error = ConfigureOcr(backend, language, ocr);
                    if (len(error)) {
                        SetOcrSetupFailure(*this, error, language);
                        return 1;
                    }
                    if (canPersist) {
                        cacheIdentity = OcrCacheIdentityTemp(ocr);
                    }
                    ready = true;
                }
                if (!ReadOcrPage(engine, page, rotations[i], input, ocr, OcrPageMode::Add, &cancelled, cacheIdentity,
                                 result)) {
                    str::ReplaceWithCopy(&failMsg, fmt(Tr("Couldn't recognize text on page %d.").s, page));
                    return 1;
                }
                if (result.nCodepoints) {
                    content = result.text;
                }
            }
        }
        if (!text.Append(content) || !text.AppendChar('\n')) {
            return 1;
        }
    }
    if (AtomicIntGet(&cancelled) || engine->TextCacheRevision() != revision) {
        return 1;
    }
    return file::WriteFileAtomic(destPath, ToStr(text)) ? 0 : 1;
}
#endif

PdfToolJob* NewOcrTextJob(WindowTab* tab, Str range, Str destPath) {
#if OS_WASM
    return nullptr;
#else
    if (!CanRecognizePages(tab) || !len(destPath) || path::IsSame(tab->filePath, destPath)) {
        return nullptr;
    }
    auto* dm = tab->AsFixed();
    if (!dm) {
        return nullptr;
    }
    Vec<int> pages;
    if (!PageRangeOk(range, dm->PageCount(), true, pages)) {
        return nullptr;
    }
    auto* job = new OcrTextJob();
    InitJob(job, StrL("ExtractOcrText"), destPath, Tr("Failed to extract text."), Tr("Extract Text"));
    job->engine = dm->GetEngine();
    job->engine->AddRef();
    job->pages = pages;
    for (int page : pages) {
        VecAppend(job->rotations, dm->PageRotation(page));
    }
    job->language = str::Dup(DefaultOcrLanguage());
    job->backend = PreferredOcr();
    job->revision = job->engine->TextCacheRevision();
    job->canPersist = CanPersistPageOcr(job->engine);
    job->canCancel = true;
    job->nTotal = len(pages);
    job->done = PdfToolDone::ShowDest;
    return job;
#endif
}

bool IsPageOcrRunning(MainWindow* win) {
#if !OS_WASM
    for (auto* job : gPageOcrJobs) {
        if (PageOcrWindow(job) == win && win && !AtomicIntGet(&job->cancelled)) {
            return true;
        }
    }
#endif
    return false;
}

void CancelPageOcr(MainWindow* win) {
#if !OS_WASM
    for (auto* job : gPageOcrJobs) {
        if (win && PageOcrWindow(job) == win && !AtomicIntGet(&job->cancelled)) {
            if (job->request == PageOcrRequest::Automatic) {
                for (auto* tab : win->Tabs()) {
                    if (tab->lifetimeId == job->tabId) {
                        tab->autoOcr = false;
                        break;
                    }
                }
                ToolbarUpdateStateForWindow(win, false);
            }
            AtomicIntSet(&job->cancelled, 1);
            RemoveNotificationsForGroup(win, kNotifPageOcr);
            return;
        }
    }
#endif
}

bool CanRecognizePages(WindowTab* tab) {
    auto* engine = tab ? tab->GetEngine() : nullptr;
    return !OS_WASM && engine && (IsPdfDoc(tab) || engine->isImageCollection) && HasPermission(Perm::CopySelection) &&
           (gDisableDocumentRestrictions || engine->allowsCopyingText);
}

#if !OS_WASM
static void StartPageOcr(MainWindow* win, const Vec<int>& pages, Str language, OcrPageMode mode,
                         PageOcrRequest request) {
    auto* tab = win ? win->CurrentTab() : nullptr;
    auto* dm = tab ? tab->AsFixed() : nullptr;
    if (!dm || !CanRecognizePages(tab) || !len(pages)) {
        return;
    }
    auto* engine = dm->GetEngine();
    if (!len(language)) {
        language = DefaultOcrLanguage();
    }
    if (!PdfOcrLanguageOk(language)) {
        ShowWarningNotification(win, Tr("Enter an OCR language code such as eng or eng+deu."), kNotif5SecsTimeOut);
        return;
    }
    for (auto* running : gPageOcrJobs) {
        if (running->win != win || running->windowId != win->lifetimeId) {
            continue;
        }
        if (request == PageOcrRequest::Automatic || running->request == PageOcrRequest::Manual) {
            return;
        }
        AtomicIntSet(&running->cancelled, 1);
    }
    auto* job = new PageOcrJob();
    job->win = win;
    job->windowId = win->lifetimeId;
    job->tabId = tab->lifetimeId;
    job->engine = engine;
    engine->AddRef();
    int pageCount = engine->PageCount();
    for (int page : pages) {
        if (page >= 1 && page <= pageCount) {
            VecAppend(job->pages, page);
            VecAppend(job->rotations, dm->PageRotation(page));
        }
    }
    if (!len(job->pages)) {
        delete job;
        return;
    }
    if (!VecResize(job->outcomes, len(job->pages))) {
        delete job;
        return;
    }
    for (auto& outcome : job->outcomes) {
        outcome = OcrPageStatus::Pending;
    }
    job->textRevision = engine->TextCacheRevision();
    job->canPersist = CanPersistPageOcr(engine);
    job->mode = mode;
    job->request = request;
    job->language = str::Dup(language);
    job->backend = PreferredOcr();
    VecAppend(gPageOcrJobs, job);
    if (request == PageOcrRequest::Manual) {
        NotificationCreateArgs args;
        args.win = win;
        args.msg = Tr("Recognizing text...");
        args.groupId = kNotifPageOcr;
        args.tab = tab;
        args.onClosed = MkFunc1(OnOcrNotifClosed, job);
        ShowNotification(args);
    }
    ThreadHandle thread = StartThread(MkFunc0(RunPageOcr, job), StrL("RecognizePageOcr"));
    if (thread) {
        SafeCloseThreadHandle(&thread);
        return;
    }
    job->status = str::Dup(Tr("Couldn't start OCR."));
    job->languageUnavailable = request == PageOcrRequest::Automatic;
    FinishPageOcr(job);
}
#endif

void RecognizeTextOnPages(MainWindow* win, const Vec<int>& pages, Str language, OcrPageMode mode) {
#if !OS_WASM
    StartPageOcr(win, pages, language, mode, PageOcrRequest::Manual);
#endif
}

void ScheduleAutoOcr(MainWindow* win, DisplayModel* dm) {
#if !OS_WASM
    if (!dm || !uitask::IsMainUIThread()) {
        return;
    }
    auto* tab = win->CurrentTab();
    if (!tab || !tab->autoOcr || tab->AsFixed() != dm || !CanRecognizePages(tab)) {
        return;
    }
    for (auto* job : gPageOcrJobs) {
        if (PageOcrWindow(job) == win) {
            return;
        }
    }
    auto* engine = dm->GetEngine();
    u64 revision = engine->TextCacheRevision();
    int count = dm->PageCount();
    if (tab->autoOcrRevision != revision || len(tab->autoOcrAttempted) != count) {
        tab->autoOcrRevision = revision;
        VecReset(tab->autoOcrAttempted);
        if (!VecResize(tab->autoOcrAttempted, count)) {
            return;
        }
    }
    int first = dm->FirstVisiblePageNo();
    for (int page = first; dm->ValidPageNo(page) && dm->PageVisible(page); page++) {
        if (tab->autoOcrAttempted[page - 1] || engine->HasOcrText(page)) {
            continue;
        }
        Vec<int> pages;
        VecAppend(pages, page);
        StartPageOcr(win, pages, {}, OcrPageMode::Add, PageOcrRequest::Automatic);
        return;
    }
#endif
}

void ToggleAutoOcr(MainWindow* win) {
#if !OS_WASM
    auto* tab = win->CurrentTab();
    if (!CanRecognizePages(tab)) {
        return;
    }
    tab->autoOcr = !tab->autoOcr;
    VecReset(tab->autoOcrAttempted);
    if (tab->autoOcr) {
        ScheduleAutoOcr(win, win->AsFixed());
    } else {
        for (auto* job : gPageOcrJobs) {
            if (job->tabId == tab->lifetimeId && job->request == PageOcrRequest::Automatic) {
                AtomicIntSet(&job->cancelled, 1);
            }
        }
    }
    ToolbarUpdateStateForWindow(win, false);
#endif
}

void RecognizeTextOnPage(MainWindow* win, Str language) {
    auto* dm = win ? win->AsFixed() : nullptr;
    if (dm) {
        Vec<int> pages;
        VecAppend(pages, dm->CurrentPageNo());
        RecognizeTextOnPages(win, pages, language, OcrPageMode::Add);
    }
}

static void RunOcrRange(MainWindow* win, Str range, Str language, OcrPageMode mode) {
    auto* dm = win ? win->AsFixed() : nullptr;
    Vec<int> pages;
    if (dm && ParseDeletePages(range, dm->PageCount(), pages)) {
        RecognizeTextOnPages(win, pages, language, mode);
    } else if (win) {
        ShowWarningNotification(win, Tr("Enter a valid page range."), kNotif5SecsTimeOut);
    }
}

void RecognizeTextRange(MainWindow* win, Str range, Str language) {
    if (len(range)) {
        RunOcrRange(win, range, language, OcrPageMode::Add);
    } else {
        ShowRecognizeRangeDialog(win);
    }
}

void RedoPageOcr(MainWindow* win, Str range, Str language) {
    if (auto* dm = win ? win->AsFixed() : nullptr) {
        if (!len(range)) {
            range = fmt("%d", dm->CurrentPageNo());
        }
        RunOcrRange(win, range, language, OcrPageMode::Redo);
    }
}

void SelectOcrThumbnail(Vec<int>& pages, int& anchor, int page, bool extend, bool toggle) {
    if (extend && anchor > 0) {
        VecClear(pages);
        for (int p = std::min(anchor, page); p <= std::max(anchor, page); p++) {
            VecAppend(pages, p);
        }
        return;
    }
    anchor = page;
    if (!toggle) {
        VecClear(pages);
    }
    if (toggle && VecRemove(pages, page)) {
        return;
    }
    VecAppend(pages, page);
    VecSort(pages, [](const int* a, const int* b) { return (*a > *b) - (*a < *b); });
}

#if !OS_WASM
struct PdfOcrJob : PdfToolJob {
    EngineBase* engine = nullptr;
    Vec<int> pages;
    OcrBackend backend = OcrBackend::Auto;
    PdfOcrText textMode = PdfOcrText::Keep;
    Str language;

    ~PdfOcrJob() override {
        SafeEngineRelease(&engine);
        str::Free(language);
    }

    int Run() override {
        OcrEngine ocr;
        auto error = ConfigureOcr(backend, language, ocr);
        if (len(error)) {
            SetOcrSetupFailure(*this, error, language);
            return 1;
        }
        EngineBase* source = engine;
        EngineBase* converted = nullptr;
        TempStr tmpPath;
        defer {
            SafeEngineRelease(&converted);
            if (len(tmpPath)) {
                file::Delete(tmpPath);
            }
        };
        if (engine->isImageCollection) {
            if (path::IsSame(engine->FilePath(), destPath)) {
                return 1;
            }
            tmpPath = GetTempFilePathTemp(StrL("image-ocr"));
            if (!len(tmpPath) || !PdfCreator::SaveImageCollectionAsPdf(tmpPath, engine, &cancelled)) {
                return 1;
            }
            converted = CreateEngineMupdfFromFile(tmpPath, FileType::PDF, (int)engine->fileDPI);
            if (!converted || converted->PageCount() != engine->PageCount()) {
                return 1;
            }
            source = converted;
        }
        auto progress = MkFunc1(PostPdfToolJobProgress, (PdfToolJob*)this);
        auto result = SaveSearchablePdf(source, pages, ocr, textMode, destPath, &cancelled, progress);
        if (result == PdfOcrResult::NoText) {
            str::ReplaceWithCopy(&failMsg, Tr("No new text was recognized on the selected pages."));
        }
        return result == PdfOcrResult::Saved ? 0 : 1;
    }
};
#endif

PdfToolJob* NewPdfOcrJob(EngineBase* engine, const Vec<int>& pages, Str language, PdfOcrText textMode, Str destPath) {
#if OS_WASM
    return nullptr;
#else
    auto* job = new PdfOcrJob();
    InitJob(job, StrL("SaveSearchablePdf"), destPath, Tr("Couldn't save the searchable PDF."),
            Tr("Save as Searchable PDF"));
    engine->AddRef();
    job->engine = engine;
    job->backend = PreferredOcr();
    job->textMode = textMode;
    job->pages = pages;
    job->language = str::Dup(language);
    job->nTotal = len(pages);
    job->canCancel = true;
    return job;
#endif
}

// render threads already render the document's pages concurrently, so one
// more thread may too; the reference keeps the engine alive
struct ImagesJob : PdfToolJob {
    EngineBase* engine = nullptr;
    int rotation = 0;
    Vec<int> pages;
    int dpi = 0;

    ~ImagesJob() override { SafeEngineRelease(&engine); }
    int Run() override {
        Str firstPath;
        auto onProgress = MkFunc1(PostPdfToolJobProgress, (PdfToolJob*)this);
        int nOk = ConvertPagesToImages(engine, rotation, destPath, pages, dpi, &firstPath, onProgress);
        logf("ImagesJob: wrote %d of %d file(s)\n", nOk, len(pages));
        if (nOk == 0) {
            str::Free(firstPath);
            return 1;
        }
        // the file the dialog shows
        str::Free(destPath);
        destPath = firstPath;
        return 0;
    }
};

PdfToolJob* NewImagesJob(EngineBase* engine, int rotation, Str templatePath, const Vec<int>& pages, int dpi) {
    auto* job = new ImagesJob();
    InitJob(job, StrL("ConvertPdfToImages"), templatePath, Tr("Failed to convert to images."), Tr("Convert to Images"));
    engine->AddRef();
    job->engine = engine;
    job->rotation = rotation;
    job->pages = pages;
    job->dpi = dpi;
    job->nTotal = len(pages);
    job->done = PdfToolDone::ShowDest;
    return job;
}

// lays the book out anew from its file: no engine of the UI's is touched
struct EpubToPdfJob : PdfToolJob {
    Str srcPath; // owned
    float pageDx = 0;
    float pageDy = 0;
    int fontSize = 0;

    ~EpubToPdfJob() override { str::Free(srcPath); }
    int Run() override {
        int nPages = EngineMupdfEbookToPdf(srcPath, destPath, pageDx, pageDy, (float)fontSize);
        logf("ConvertEpubToPdf: wrote %d pages\n", nPages);
        return nPages > 0 ? 0 : 1;
    }
};

PdfToolJob* NewEpubToPdfJob(Str srcPath, Str destPath, const EbookPdfPageSize& ps, int fontSize) {
    auto* job = new EpubToPdfJob();
    InitJob(job, StrL("ConvertEpubToPdf"), destPath, Tr("Failed to save a file"), Tr("Convert EPUB to PDF"));
    job->srcPath = str::Dup(srcPath);
    job->pageDx = ps.dx;
    job->pageDy = ps.dy;
    job->fontSize = fontSize;
    return job;
}

struct CajToPdfJob : PdfToolJob {
    Str srcPath; // owned

    ~CajToPdfJob() override { str::Free(srcPath); }
    int Run() override {
        if (ConvertCajToPdf(srcPath, destPath)) {
            return 0;
        }
        str::ReplaceWithCopy(&failMsg, CajErrorReasonTemp(srcPath));
        return 1;
    }
};

PdfToolJob* NewCajToPdfJob(Str srcPath, Str destPath) {
    auto* job = new CajToPdfJob();
    InitJob(job, StrL("ConvertCajToPdf"), destPath, {}, Tr("Convert CAJ to PDF"));
    job->srcPath = str::Dup(srcPath);
    return job;
}

// converts the open document: its engine already serves concurrent render
// threads (OFD conversion holds docLock); the reference keeps it alive
struct ConvertToPdfJob : PdfToolJob {
    EngineBase* engine = nullptr;

    ~ConvertToPdfJob() override { SafeEngineRelease(&engine); }
    int Run() override { return ConvertDocToPdf(engine, destPath) ? 0 : 1; }
};

PdfToolJob* NewConvertToPdfJob(EngineBase* engine, Str destPath) {
    auto* job = new ConvertToPdfJob();
    InitJob(job, StrL("ConvertToPdf"), destPath, Tr("Failed to save a file"), Tr("Convert to PDF"));
    engine->AddRef();
    job->engine = engine;
    return job;
}

// merges into a temp file, then copies it over destPath, which may be one of
// the sources
struct MergeJob : PdfToolJob {
    StrVec paths;
    StrVec passwords;
    Vec<PdfMergePage> pages;

    int Run() override {
        Vec<PdfMergeSource> srcs;
        for (int i = 0; i < len(paths); i++) {
            VecAppend(srcs, PdfMergeSource{paths[i], passwords[i]});
        }
        TempStr mergedPath = GetTempFilePathTemp(StrL("merge"));
        bool ok = len(mergedPath) > 0 && EngineMupdfMergePdfs(srcs, pages, mergedPath);
        if (ok) {
            Str data = file::ReadFile(mergedPath);
            ok = len(data) > 0 && file::WriteFile(destPath, data);
            str::Free(data);
        }
        if (len(mergedPath) > 0) {
            file::Delete(mergedPath);
        }
        logf("MergeJob: %d pages from %d files to '%s', ok: %d\n", len(pages), len(srcs), destPath, (int)ok);
        return ok ? 0 : 1;
    }
};

// srcCopy: a copy of the first source with its unsaved changes, deleted after
PdfToolJob* NewMergeJob(const Vec<PdfMergeSource>& srcs, const Vec<PdfMergePage>& pages, Str srcCopy, Str destPath) {
    auto* job = new MergeJob();
    InitJob(job, StrL("MergePdf"), destPath, fmt(Tr("Couldn't save '%s'").s, destPath), Tr("Merge PDF"));
    for (const PdfMergeSource& src : srcs) {
        job->paths.Append(src.path);
        job->passwords.Append(src.password);
    }
    if (len(srcCopy) > 0) {
        job->paths.SetAt(0, srcCopy);
        job->tmpPath = str::Dup(srcCopy);
    }
    job->pages = pages;
    job->done = PdfToolDone::ReloadDest;
    return job;
}

// a big PDF takes seconds to rewrite: off the UI thread
void StartPdfToolJob(PdfToolJob* job) {
    AtomicIntInc(&gDangerousThreadCount);
    RunAsync(MkFunc0(PdfToolJobThread, job), StrL("PdfToolJob"));
}
