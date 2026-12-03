/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct OcrEngine;
struct PageText;
struct Pixmap;

TempStr OcrCacheIdentityTemp(const OcrEngine& ocr);
TempStr OcrCachePathTemp(Str identity, const Pixmap& pixels, int pageNo);
bool ReadOcrCache(Str path, PageText& result);
void WriteOcrCache(Str path, const PageText& result);
