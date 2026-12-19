/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Ported from the SumatraPDF+ fork by tinypocket
// (github.com/tinypocket/sumatrapdf, branch sumatraplus-ui-updates).

struct MainWindow;

// View > Trim > Trim Headers and Footers Manually...: sample pages with a top
// and a bottom band to drag. Applies the result to the document (remembered
// per document). Orig runs it modally and returns true when OK applied it; ng
// opens the window and returns true when it is up.
bool ShowTrimHeadersFootersDialog(MainWindow* win);
