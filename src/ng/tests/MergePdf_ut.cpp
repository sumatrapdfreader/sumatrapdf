/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/File.h"
#include "base/GuessFileType.h"

#include "gui/UIModels.h"

#include "EngineBase.h"
#include "EngineAll.h"

// must be last to over-write assert()
#include "base/tests/UtAssert.h"

TempStr TestDocPathTemp(Str relPath);

static void PosterGridTests() {
    PdfSheetLayout s;
    s.poster = true;
    s.size = {600, 800};
    s.margin = 20;
    s.overlap = 20;
    s.posterScale = 1.5f;
    PdfPosterGrid g;
    utassert(PdfPosterGridForPage({720, 600}, s, g));
    utassert(g.columns == 2 && g.rows == 2);
    utassert(g.stepX == 540 && g.stepY == 740);
    utassert(g.offsetX == 10 && g.offsetY == 300);
    s.posterScale = 1;
    utassert(PdfPosterGridForPage({560, 760}, s, g));
    utassert(g.columns == 1 && g.rows == 1);
    utassert(PdfPosterGridForPage({561, 760}, s, g));
    utassert(g.columns == 2 && g.rows == 1);
    s.posterScale = 0;
    s.columns = 2;
    s.rows = 3;
    utassert(PdfPosterGridForPage({550, 900}, s, g));
    utassert(g.scale == 2 && g.offsetX == 0 && g.offsetY == 220);
    s.overlap = 560;
    utassert(!PdfPosterGridForPage({550, 900}, s, g));
}

void MergePdf_UnitTests() {
    PosterGridTests();
    TempStr basePath = TestDocPathTemp(StrL("docs/test/zlib.3.pdf"));
    TempStr addPath = TestDocPathTemp(StrL("docs/test/bookmarks.pdf"));
    TempStr destPath = GetTempFilePathTemp(StrL("merge-pdf-test"));
    EngineBase* base = CreateEngineFromFile(basePath, nullptr, true);
    EngineBase* add = CreateEngineFromFile(addPath, nullptr, true);
    utassert(base && add);
    if (!base || !add) {
        SafeEngineRelease(&base);
        SafeEngineRelease(&add);
        return;
    }
    Vec<PdfMergeSource> sources;
    VecAppend(sources, PdfMergeSource{basePath, {}});
    VecAppend(sources, PdfMergeSource{addPath, {}});
    Vec<PdfMergePage> pages;
    VecAppend(pages, PdfMergePage{1, 1, 90});
    VecAppend(pages, PdfMergePage{0, 1});
    VecAppend(pages, PdfMergePage{1, 1});
    int expectedPages = len(pages);
    RectF addBox = add->PageMediabox(1);
    utassert(EngineMupdfMergePdfs(sources, pages, destPath));
    SafeEngineRelease(&base);
    SafeEngineRelease(&add);
    utassert(file::Exists(destPath));
    EngineBase* merged = CreateEngineMupdfFromFile(destPath, FileType::PDF, 96);
    utassert(merged && merged->PageCount() == expectedPages);
    if (!merged || merged->PageCount() != expectedPages) {
        SafeEngineRelease(&merged);
        file::Delete(destPath);
        return;
    }
    // turned by 90: as wide as it was tall
    utassert(lroundf(merged->PageMediabox(1).dx) == lroundf(addBox.dy));
    utassert(lroundf(merged->PageMediabox(3).dx) == lroundf(addBox.dx));
    SafeEngineRelease(&merged);
    file::Delete(destPath);
}
