/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// macOS: make SumatraPDF.app the default app for the file types it declares

bool CanConfigureFileAssociations();
// ext is without the dot: "pdf"
bool IsDefaultAppForExt(Str ext);
// onDone runs on the ui thread once Launch Services answered for all of them
void SetDefaultAppForExts(const StrVec& exts, const Func0& onDone);

