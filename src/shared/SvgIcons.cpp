/* Tabler icon source links updated from master/icons to main/icons/outline
   after https://github.com/tabler/tabler-icons/commit/143d38918613a3e13998713fe7aaa1f246df3e6e
 */

/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#if !defined(SUMATRA_NG)
#include "base/Pixmap.h"

extern "C" {
#include <mupdf/fitz.h>
}

#include "ImageReader.h"
#include "EmbeddedResources.h"
#include "Theme.h"
#endif
#include "SvgIcons.h"

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/folder.svg
const char* gIconFileOpen =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M5 4h4l3 3h7a2 2 0 0 1 2 2v8a2 2 0 0 1 -2 2h-14a2 2 0 0 1 -2 -2v-11a2 2 0 0 1 2 -2" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/printer.svg
const char* gIconPrint =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M17 17h2a2 2 0 0 0 2 -2v-4a2 2 0 0 0 -2 -2h-14a2 2 0 0 0 -2 2v4a2 2 0 0 0 2 2h2" />
  <path d="M17 9v-4a2 2 0 0 0 -2 -2h-6a2 2 0 0 0 -2 2v4" />
  <rect x="7" y="13" width="10" height="8" rx="2" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/arrow-left.svg
const char* gIconPagePrev =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <line x1="5" y1="12" x2="19" y2="12" />
  <line x1="5" y1="12" x2="11" y2="18" />
  <line x1="5" y1="12" x2="11" y2="6" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/arrow-right.svg
const char* gIconPageNext =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <line x1="5" y1="12" x2="19" y2="12" />
  <line x1="13" y1="18" x2="19" y2="12" />
  <line x1="13" y1="6" x2="19" y2="12" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/arrow-bar-to-left.svg
const char* gIconChapterPrev =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M10 12l10 0" />
  <path d="M10 12l4 4" />
  <path d="M10 12l4 -4" />
  <path d="M4 4l0 16" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/arrow-bar-to-right.svg
const char* gIconChapterNext =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M14 12l-10 0" />
  <path d="M14 12l-4 4" />
  <path d="M14 12l-4 -4" />
  <path d="M20 4l0 16" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/layout-rows.svg
const char* gIconLayoutContinuous =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <rect x="3" y="3" width="18" height="18" rx="2" />
  <line x1="3" y1="12" x2="21" y2="12" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/square.svg
const char* gIconLayoutSinglePage =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <rect x="4" y="4" width="16" height="16" rx="2" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/letter-case.svg
const char* gIconMatchCase =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <circle cx="18" cy="16" r="3" />
  <line x1="21" y1="13" x2="21" y2="19" />
  <path d="M3 19l5 -13l5 13" />
  <line x1="5" y1="14" x2="11" y2="14" />
</svg>)";

// "match whole word": lowercase "ab" over an underline bracketed at both ends,
// suggesting a complete word delimited by word boundaries (like VS Code's
// whole-word toggle). Custom icon drawn in the tabler stroke style.
const char* gIconMatchWholeWord =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <circle cx="7" cy="11" r="2.5" />
  <line x1="9.5" y1="8.5" x2="9.5" y2="13.5" />
  <line x1="14.5" y1="6" x2="14.5" y2="13.5" />
  <circle cx="17" cy="11" r="2.5" />
  <path d="M3 16v3h18v-3" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/zoom-in.svg
const char* gIconZoomIn =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <circle cx="10" cy="10" r="7" />
  <line x1="7" y1="10" x2="13" y2="10" />
  <line x1="10" y1="7" x2="10" y2="13" />
  <line x1="21" y1="21" x2="15" y2="15" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/zoom-out.svg
const char* gIconZoomOut =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <circle cx="10" cy="10" r="7" />
  <line x1="7" y1="10" x2="13" y2="10" />
  <line x1="21" y1="21" x2="15" y2="15" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/device-floppy.svg
const char* gIconSave =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M18 20h-12a2 2 0 0 1 -2 -2v-12a2 2 0 0 1 2 -2h9l5 5v9a2 2 0 0 1 -2 2" />
  <circle cx="12" cy="13" r="2" />
  <polyline points="4 8 10 8 10 4" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/file-plus.svg
// a document with a plus: saving the changes into a new PDF
const char* gIconSaveToNewFile =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M14 3v4a1 1 0 0 0 1 1h4" />
  <path d="M17 21h-10a2 2 0 0 1 -2 -2v-14a2 2 0 0 1 2 -2h7l5 5v11a2 2 0 0 1 -2 2z" />
  <line x1="12" y1="11" x2="12" y2="17" />
  <line x1="9" y1="14" x2="15" y2="14" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/rotate-2.svg - modified
const char* gIconRotateLeft =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M15 4.55a8 8 0 0 0 -6 14.9m0 -5.45v6h-6"/>
  <circle cx="18.37" cy="7.16" r="0.15"/>
  <circle cx="13" cy="19.94" r="0.15"/>
  <circle cx="16.84" cy="18.37" r="0.15"/>
  <circle cx="19.37" cy="15.1" r="0.15"/>
  <circle cx="19.94" cy="11" r="0.15"/>
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/rotate-clockwise-2.svg - modified
const char* gIconRotateRight =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M9 4.55a8 8 0 0 1 6 14.9m0 -5.45v6h6"/>
  <circle cx="5.63" cy="7.16" r="0.15"/>
  <circle cx="4.06" cy="11" r="0.15"/>
  <circle cx="4.63" cy="15.1" r="0.15"/>
  <circle cx="7.16" cy="18.37" r="0.15"/>
  <circle cx="11" cy="19.94" r="0.15"/>
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/copy.svg
const char* gIconCopy =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M16 8v-2a2 2 0 0 0 -2 -2h-8a2 2 0 0 0 -2 2v8a2 2 0 0 0 2 2h2" />
  <rect x="8" y="8" width="12" height="12" rx="2" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/language.svg
const char* gIconTranslate =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M4 5h7" />
  <path d="M9 3v2c0 4.418 -2.239 8 -5 8" />
  <path d="M5 9c0 2.144 2.952 3.908 6.7 4" />
  <path d="M12 20l4 -9l4 9" />
  <path d="M19.1 18h-6.2" />
</svg>)";

const char* gIconOcr =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M8 3H5a2 2 0 0 0-2 2v3m13-5h3a2 2 0 0 1 2 2v3M3 16v3a2 2 0 0 0 2 2h3m8 0h3a2 2 0 0 0 2-2v-3" />
  <path d="M7 8h10M7 12h10M7 16h6" />
</svg>)";

const char* gIconSpeak =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M15 8a5 5 0 0 1 0 8" />
  <path d="M17.7 5a9 9 0 0 1 0 14" />
  <path d="M6 15h-2a1 1 0 0 1 -1 -1v-4a1 1 0 0 1 1 -1h2l3.5 -4.5a.8 .8 0 0 1 1.5 .5v14a.8 .8 0 0 1 -1.5 .5l-3.5 -4.5" />
</svg>)";

// tabler player-pause
const char* gIconPauseSpeaking =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M6 5v14" />
  <path d="M18 5v14" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/arrow-back-up.svg
const char* gIconNavigateBack =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M9 14l-4 -4l4 -4" />
  <path d="M5 10h11a4 4 0 1 1 0 8h-1" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/arrow-forward-up.svg
const char* gIconNavigateForward =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M15 14l4 -4l-4 -4" />
  <path d="M19 10h-11a4 4 0 1 0 0 8h1" />
</svg>)";

// undo / redo: like tabler arrow-back-up / arrow-forward-up, but with a wider
// loop and a longer tail so they don't read as the toolbar's Back / Forward
const char* gIconUndo =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M9 13l-5 -4l5 -4" />
  <path d="M4 9h10a5 5 0 0 1 0 10h-6" />
</svg>)";

const char* gIconRedo =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M15 13l5 -4l-5 -4" />
  <path d="M20 9h-10a5 5 0 0 0 0 10h6" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/message-chatbot.svg
const char* gIconAIChat =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M18 4a3 3 0 0 1 3 3v8a3 3 0 0 1 -3 3h-5l-5 3v-3h-2a3 3 0 0 1 -3 -3v-8a3 3 0 0 1 3 -3h12z" />
  <path d="M9.5 9h.01" />
  <path d="M14.5 9h.01" />
  <path d="M9.5 13a3.5 3.5 0 0 0 5 0" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/search.svg
const char* gIconSearch =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <circle cx="10" cy="10" r="7" />
  <line x1="21" y1="21" x2="15" y2="15" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/list-search.svg
const char* gIconFindAnnotation =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <circle cx="15" cy="14" r="4" />
  <line x1="18" y1="17" x2="21" y2="20" />
  <line x1="3" y1="6" x2="20" y2="6" />
  <line x1="3" y1="12" x2="8" y2="12" />
  <line x1="3" y1="18" x2="8" y2="18" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/chevron-up.svg
const char* gIconChevronUp =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <polyline points="6 15 12 9 18 15" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/chevron-down.svg
const char* gIconChevronDown =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <polyline points="6 9 12 15 18 9" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/x.svg
const char* gIconClose =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <line x1="18" y1="6" x2="6" y2="18" />
  <line x1="6" y1="6" x2="18" y2="18" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/pin.svg
// tabler arrows-diagonal: expand the compact find bar into a floating window
const char* gIconArrowsDiagonal =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M16 4l4 0l0 4" />
  <path d="M14 10l6 -6" />
  <path d="M8 20l-4 0l0 -4" />
  <path d="M4 20l6 -6" />
</svg>)";

// tabler arrows-diagonal-minimize-2: dock the floating window back to the bar
const char* gIconArrowsDiagonalMinimize =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M18 10l-4 0l0 -4" />
  <path d="M20 4l-6 6" />
  <path d="M6 14l4 0l0 4" />
  <path d="M10 14l-6 6" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/list.svg
const char* gIconHomeList =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <line x1="9" y1="6" x2="20" y2="6" />
  <line x1="9" y1="12" x2="20" y2="12" />
  <line x1="9" y1="18" x2="20" y2="18" />
  <line x1="5" y1="6" x2="5" y2="6.01" />
  <line x1="5" y1="12" x2="5" y2="12.01" />
  <line x1="5" y1="18" x2="5" y2="18.01" />
</svg>)";

const char* gIconSidebar =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <rect x="3" y="4" width="18" height="16" rx="2" />
  <path d="M9 4v16m-4-12h2m-2 4h2m-2 4h2" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/bookmark.svg
const char* gIconSidebarBookmarks =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M18 7v14l-6 -4l-6 4v-14a4 4 0 0 1 4 -4h4a4 4 0 0 1 4 4z" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/star.svg
// a page with a folded corner: a document (the Favorites tree's file rows)
const char* gIconDocument =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M14 3v4a1 1 0 0 0 1 1h4" />
  <path d="M17 21h-10a2 2 0 0 1 -2 -2v-14a2 2 0 0 1 2 -2h7l5 5v11a2 2 0 0 1 -2 2z" />
</svg>)";

const char* gIconSidebarFavorites =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M12 17.75l-6.172 3.245l1.179 -6.873l-5 -4.867l6.9 -1l3.086 -6.253l3.086 6.253l6.9 1l-5 4.867l1.179 6.873z" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/layout-grid.svg
const char* gIconHomeThumbnails =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <rect x="4" y="4" width="6" height="6" rx="1" />
  <rect x="14" y="4" width="6" height="6" rx="1" />
  <rect x="4" y="14" width="6" height="6" rx="1" />
  <rect x="14" y="14" width="6" height="6" rx="1" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/pin.svg
const char* gIconSigValid =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="2" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M12 12m-9 0a9 9 0 1 0 18 0a9 9 0 1 0 -18 0" />
  <path d="M9 12l2 2l4 -4" />
</svg>)";

const char* gIconSigProblem =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="2" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M12 9v4" />
  <path d="M10.363 3.591l-8.106 13.534a1.914 1.914 0 0 0 1.636 2.871h16.214a1.914 1.914 0 0 0 1.636 -2.87l-8.106 -13.536a1.914 1.914 0 0 0 -3.274 0z" />
  <path d="M12 16h.01" />
</svg>)";

const char* gIconSigInvalid =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="2" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M12 12m-9 0a9 9 0 1 0 18 0a9 9 0 1 0 -18 0" />
  <path d="M10 10l4 4m0 -4l-4 4" />
</svg>)";

const char* gIconSidebarSignatures =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="2" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M3 17c3.333 -3.333 5 -6 5 -8c0 -3 -1 -3 -2 -3s-2.032 1.085 -2 3c.034 2.048 1.658 4.877 2.5 6c1.5 2 2.5 2.5 3.5 1l2 -3c.333 2.667 1.333 4 3 4c.53 0 2.639 -2 3 -2c.517 0 1.517 .667 3 2" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/stack-2.svg
const char* gIconSidebarLayers =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M12 4l-8 4l8 4l8 -4l-8 -4" />
  <path d="M4 12l8 4l8 -4" />
  <path d="M4 16l8 4l8 -4" />
</svg>)";

const char* gIconPin =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M15 4.5l4.5 4.5" />
  <path d="M14.5 9.5l-5 5" />
  <path d="M9 15l-4 4" />
  <path d="M9.5 4l10.5 10.5l-5.5 0.5l-4 4l-1 -4.5l-4.5 -1l4 -4z" />
</svg>)";

// tabler "eye"
const char* gIconEye =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M10 12a2 2 0 1 0 4 0a2 2 0 0 0 -4 0" />
  <path d="M21 12c-2.4 4 -5.4 6 -9 6c-3.6 0 -6.6 -2 -9 -6c2.4 -4 5.4 -6 9 -6c3.6 0 6.6 2 9 6" />
</svg>)";

// tabler "list-details"
const char* gIconListDetails =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M13 5h8" />
  <path d="M13 9h5" />
  <path d="M13 15h8" />
  <path d="M13 19h5" />
  <path d="M3 4m0 1a1 1 0 0 1 1 -1h4a1 1 0 0 1 1 1v4a1 1 0 0 1 -1 1h-4a1 1 0 0 1 -1 -1z" />
  <path d="M3 14m0 1a1 1 0 0 1 1 -1h4a1 1 0 0 1 1 1v4a1 1 0 0 1 -1 1h-4a1 1 0 0 1 -1 -1z" />
</svg>)";

// tabler "current-location"
const char* gIconCurrentLocation =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M12 12m-3 0a3 3 0 1 0 6 0a3 3 0 1 0 -6 0" />
  <path d="M12 12m-8 0a8 8 0 1 0 16 0a8 8 0 1 0 -16 0" />
  <path d="M12 2l0 2" />
  <path d="M12 20l0 2" />
  <path d="M20 12l2 0" />
  <path d="M2 12l2 0" />
</svg>)";

// tabler "help-circle"
const char* gIconHelpCircle =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M12 12m-9 0a9 9 0 1 0 18 0a9 9 0 1 0 -18 0" />
  <path d="M12 17l0 .01" />
  <path d="M12 13.5a1.5 1.5 0 0 1 1 -1.5a2.6 2.6 0 1 0 -3 -4" />
</svg>)";

// PDF annotation tools, drawn in the same 24px stroke style as the toolbar's
// Tabler icons.
const char* gIconEditAnnotations =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M4 20h4l11 -11a2.8 2.8 0 0 0 -4 -4l-11 11v4" />
  <path d="M13.5 6.5l4 4" />
</svg>)";

const char* gIconAnnotHighlight =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M4 17l4 3l10 -12a2.8 2.8 0 0 0 -4 -4l-10 13" />
  <path d="M12.5 6l4 3.5" />
  <path d="M3 21h18" />
</svg>)";

const char* gIconAnnotHighlightBrush =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M15 3l6 6l-9 9h-6l-3 -3z" />
  <path d="M12 6l6 6" />
  <rect x="3" y="20" width="18" height="3" rx="1" fill="currentColor" stroke="none" />
</svg>)";

const char* gIconAnnotUnderline =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M6 4v7a6 6 0 0 0 12 0v-7" />
  <path d="M4 21h16" />
</svg>)";

const char* gIconAnnotSquiggly =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M6 3v7a6 6 0 0 0 12 0v-7" />
  <path d="M3 20c1.5 -3 3 3 4.5 0s3 3 4.5 0s3 3 4.5 0s3 3 4.5 0" />
</svg>)";

const char* gIconAnnotStrikeOut =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M16 6.5a5 3 0 0 0 -4 -1.5c-2.2 0 -4 1.1 -4 2.7c0 1.2 .9 2 2.8 2.6" />
  <path d="M13 13.2c2 .5 3 1.3 3 2.7c0 1.8 -1.8 3.1 -4.2 3.1a6 4 0 0 1 -4.8 -2" />
  <path d="M4 12h16" />
</svg>)";

const char* gIconAnnotText =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M5 4h14v12l-4 4h-10z" />
  <path d="M15 20v-4h4" />
  <path d="M8 8h8" />
  <path d="M8 12h6" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/message.svg
// a speech bubble: a highlight with a comment
const char* gIconAnnotComment =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M8 9h8" />
  <path d="M8 13h6" />
  <path d="M18 4a3 3 0 0 1 3 3v8a3 3 0 0 1 -3 3h-5l-5 3v-3h-2a3 3 0 0 1 -3 -3v-8a3 3 0 0 1 3 -3h12z" />
</svg>)";

const char* gIconAnnotFreeText =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M5 8v-3h14v3" />
  <path d="M5 16v3h14v-3" />
  <path d="M9 9h6" />
  <path d="M12 9v7" />
</svg>)";

const char* gIconAnnotLine =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M5 19l14 -14" />
  <circle cx="5" cy="19" r="1.5" />
  <circle cx="19" cy="5" r="1.5" />
</svg>)";

const char* gIconAnnotSquare =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <rect x="4" y="4" width="16" height="16" rx="1" />
</svg>)";

const char* gIconAnnotCircle =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <circle cx="12" cy="12" r="8" />
</svg>)";

const char* gIconAnnotPolygon =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M12 3l8 6l-3 10h-10l-3 -10z" />
  <circle cx="12" cy="3" r="1" />
  <circle cx="20" cy="9" r="1" />
  <circle cx="17" cy="19" r="1" />
  <circle cx="7" cy="19" r="1" />
  <circle cx="4" cy="9" r="1" />
</svg>)";

const char* gIconAnnotPolyLine =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M4 18l5 -11l5 9l6 -10" />
  <circle cx="4" cy="18" r="1.2" />
  <circle cx="9" cy="7" r="1.2" />
  <circle cx="14" cy="16" r="1.2" />
  <circle cx="20" cy="6" r="1.2" />
</svg>)";

const char* gIconAnnotInk =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M4 17c4 -8 5 -11 7 -11c3 0 -2 10 0 10c1.5 0 3 -6 4.5 -6c2.5 0 -1 6 1 6c1 0 2 -2 3.5 -3" />
  <path d="M4 20h16" />
</svg>)";

const char* gIconAnnotRedact =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <rect x="4" y="5" width="16" height="14" rx="1" />
  <rect x="7" y="9" width="10" height="6" fill="currentColor" stroke="none" />
</svg>)";

const char* gIconApplyRedactions =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <rect x="4" y="5" width="16" height="14" rx="1" />
  <path d="M8 12l3 3l5 -6" />
</svg>)";

const char* gIconAnnotStamp =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M8 14c1 -2 1.5 -3.5 1.5 -6a2.5 2.5 0 0 1 5 0c0 2.5 .5 4 1.5 6" />
  <path d="M6 14h12a2 2 0 0 1 2 2v2h-16v-2a2 2 0 0 1 2 -2" />
  <path d="M5 21h14" />
</svg>)";

const char* gIconAnnotCaret =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M4 17l8 -10l8 10" />
  <path d="M8 17l4 -5l4 5" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/paperclip.svg
const char* gIconAnnotFileAttachment =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M15 7l-6.5 6.5a1.5 1.5 0 0 0 3 3l6.5 -6.5a3 3 0 0 0 -6 -6l-6.5 6.5a4.5 4.5 0 0 0 9 9l6.5 -6.5" />
</svg>)";

// the eraser's circle over a wavy stroke
const char* gIconInkEraser =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <circle cx="15" cy="9" r="6" />
  <path d="M13 7l4 4m0 -4l-4 4" />
  <path d="M3 19c1.500 -3 3.500 -3 5 0s3.500 3 5 0s3.500 -3 5 0" />
</svg>)";

// revision cloud borders: a rectangle scalloped small and large
const char* gIconCloudSmall =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M4.5 7a1.25 1.25 0 0 1 2.5 0a1.25 1.25 0 0 1 2.5 0a1.25 1.25 0 0 1 2.5 0a1.25 1.25 0 0 1 2.5 0a1.25 1.25 0 0 1 2.5 0a1.25 1.25 0 0 1 2.5 0a1.25 1.25 0 0 1 0 2.5a1.25 1.25 0 0 1 0 2.5a1.25 1.25 0 0 1 0 2.5a1.25 1.25 0 0 1 0 2.5a1.25 1.25 0 0 1 -2.5 0a1.25 1.25 0 0 1 -2.5 0a1.25 1.25 0 0 1 -2.5 0a1.25 1.25 0 0 1 -2.5 0a1.25 1.25 0 0 1 -2.5 0a1.25 1.25 0 0 1 -2.5 0a1.25 1.25 0 0 1 0 -2.5a1.25 1.25 0 0 1 0 -2.5a1.25 1.25 0 0 1 0 -2.5a1.25 1.25 0 0 1 0 -2.5z" />
</svg>)";

const char* gIconCloudLarge =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M4.5 7a2.5 2.5 0 0 1 5 0a2.5 2.5 0 0 1 5 0a2.5 2.5 0 0 1 5 0a2.5 2.5 0 0 1 0 5a2.5 2.5 0 0 1 0 5a2.5 2.5 0 0 1 -5 0a2.5 2.5 0 0 1 -5 0a2.5 2.5 0 0 1 -5 0a2.5 2.5 0 0 1 0 -5a2.5 2.5 0 0 1 0 -5z" />
</svg>)";

const char* gIconTrash =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <line x1="4" y1="7" x2="20" y2="7" />
  <line x1="10" y1="11" x2="10" y2="17" />
  <line x1="14" y1="11" x2="14" y2="17" />
  <path d="M5 7l1 12a2 2 0 0 0 2 2h8a2 2 0 0 0 2 -2l1 -12" />
  <path d="M9 7v-3a1 1 0 0 1 1 -1h4a1 1 0 0 1 1 1v3" />
</svg>)";

#if !defined(SUMATRA_NG)
// Windows 11 themes: Fluent System Icons (20px regular) in place of the
// tabler icons above. https://github.com/microsoft/fluentui-system-icons
// Copyright (c) 2020 Microsoft Corporation, MIT License
static const char* kFluentAIChat =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M7.39804 12.8088C7.57428 12.9331 7.78476 12.9997 8.00043 12.9993C8.21633 12.9995 8.42686 12.932 8.60243 12.8063C8.77993 12.6758 8.91464 12.4955 8.98943 12.2883L9.43643 10.9153C9.55086 10.571 9.74391 10.2581 10.0003 10.0014C10.2566 9.74467 10.5693 9.5512 10.9134 9.4363L12.3044 8.9853C12.4564 8.93095 12.5936 8.84214 12.7055 8.72586C12.8174 8.60957 12.9008 8.46896 12.9492 8.31503C12.9977 8.16111 13.0098 7.99806 12.9847 7.83867C12.9596 7.67927 12.8979 7.52786 12.8044 7.3963C12.6703 7.21038 12.4794 7.07314 12.2604 7.0053L10.8854 6.5583C10.5409 6.44407 10.2278 6.25111 9.97087 5.99472C9.71396 5.73833 9.52035 5.42558 9.40543 5.0813L8.95343 3.6933C8.88113 3.491 8.74761 3.31624 8.57143 3.1933C8.43877 3.09957 8.28607 3.03809 8.12548 3.01375C7.96489 2.9894 7.80083 3.00286 7.64636 3.05306C7.49188 3.10326 7.35125 3.18881 7.23564 3.3029C7.12004 3.417 7.03265 3.5565 6.98043 3.7103L6.52343 5.1103C6.40884 5.44513 6.21967 5.74954 5.97022 6.00055C5.72076 6.25157 5.41753 6.44263 5.08343 6.5593L3.69243 7.0073C3.54065 7.0617 3.40352 7.15048 3.29177 7.26669C3.18001 7.3829 3.09666 7.5234 3.04824 7.67719C2.99982 7.83097 2.98764 7.99388 3.01265 8.15315C3.03767 8.31243 3.0992 8.46376 3.19243 8.5953C3.32027 8.77475 3.50105 8.90972 3.70943 8.9813L5.08343 9.4263C5.52354 9.57278 5.90999 9.84713 6.19343 10.2143C6.35585 10.4249 6.4813 10.6616 6.56443 10.9143L7.01643 12.3053C7.08846 12.5086 7.22179 12.6845 7.39804 12.8088ZM7.48343 5.3943L8.01043 4.0173L8.44943 5.3943C8.61312 5.88745 8.88991 6.33546 9.25767 6.70253C9.62544 7.0696 10.074 7.34554 10.5674 7.5083L11.9734 8.0373L10.5914 8.4853C10.0987 8.6496 9.65095 8.92646 9.28382 9.29393C8.9167 9.66141 8.64026 10.1094 8.47643 10.6023L7.95343 11.9803L7.50443 10.6013C7.34335 10.108 7.06943 9.65913 6.70443 9.2903C6.3356 8.92226 5.88653 8.64467 5.39243 8.4793L4.01443 7.9573L5.40043 7.5073C5.88672 7.33867 6.32775 7.06051 6.68943 6.6943C7.04901 6.3266 7.32049 5.88211 7.48343 5.3943Z" fill="currentColor"/><path d="M13.5353 16.8513C13.6713 16.9475 13.8337 16.9992 14.0003 16.9993C14.1654 16.9994 14.3264 16.9484 14.4613 16.8533C14.6008 16.7548 14.7058 16.6149 14.7613 16.4533L15.0093 15.6913C15.0625 15.5329 15.1515 15.3888 15.2693 15.2703C15.3867 15.1518 15.5307 15.063 15.6893 15.0113L16.4613 14.7593C16.619 14.7048 16.7557 14.6024 16.8523 14.4663C16.9257 14.3633 16.9736 14.2444 16.9921 14.1193C17.0106 13.9942 16.9992 13.8665 16.9588 13.7467C16.9184 13.6268 16.8501 13.5183 16.7597 13.4299C16.6692 13.3415 16.5591 13.2759 16.4383 13.2383L15.6743 12.9893C15.5162 12.9368 15.3724 12.8481 15.2544 12.7305C15.1364 12.6128 15.0473 12.4693 14.9943 12.3113L14.7423 11.5383C14.6886 11.3805 14.586 11.2439 14.4493 11.1483C14.3473 11.0754 14.2295 11.0274 14.1056 11.0084C13.9816 10.9893 13.8549 10.9997 13.7357 11.0386C13.6164 11.0775 13.508 11.1439 13.4192 11.2325C13.3304 11.321 13.2636 11.4292 13.2243 11.5483L12.9773 12.3103C12.925 12.468 12.8375 12.6116 12.7213 12.7303C12.6066 12.8468 12.4667 12.9354 12.3123 12.9893L11.5393 13.2413C11.3803 13.2952 11.2422 13.3978 11.1447 13.5346C11.0472 13.6713 10.9952 13.8353 10.9961 14.0032C10.997 14.1712 11.0507 14.3346 11.1496 14.4703C11.2486 14.606 11.3877 14.7071 11.5473 14.7593L12.3103 15.0063C12.4692 15.0597 12.6136 15.149 12.7323 15.2673C12.8505 15.3856 12.939 15.5302 12.9903 15.6893L13.2433 16.4633C13.2981 16.6198 13.4001 16.7554 13.5353 16.8513ZM12.6223 14.0583L12.4433 13.9993L12.6273 13.9353C12.9291 13.8304 13.2027 13.6576 13.4273 13.4303C13.6537 13.2013 13.8248 12.9236 13.9273 12.6183L13.9853 12.4403L14.0443 12.6213C14.1463 12.928 14.3185 13.2067 14.5471 13.4352C14.7757 13.6636 15.0545 13.8356 15.3613 13.9373L15.5563 14.0003L15.3763 14.0593C15.0689 14.1615 14.7898 14.3342 14.5611 14.5636C14.3324 14.793 14.1606 15.0727 14.0593 15.3803L14.0003 15.5613L13.9423 15.3803C13.8409 15.0722 13.6687 14.792 13.4394 14.5625C13.2102 14.3329 12.9303 14.1602 12.6223 14.0583Z" fill="accentColor"/></svg>)";

static const char* kFluentChapterNext =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M5.64645 5.14645C5.82001 4.97288 6.08944 4.9536 6.28431 5.08859L6.35355 5.14645L10.8536 9.64645C11.0271 9.82001 11.0464 10.0894 10.9114 10.2843L10.8536 10.3536L6.35355 14.8536C6.15829 15.0488 5.84171 15.0488 5.64645 14.8536C5.47288 14.68 5.4536 14.4106 5.58859 14.2157L5.64645 14.1464L9.79289 10L5.64645 5.85355C5.45118 5.65829 5.45118 5.34171 5.64645 5.14645Z" fill="currentColor"/><path d="M13.5 5C13.7455 5 13.9496 5.17688 13.9919 5.41012L14 5.5V14.5C14 14.7761 13.7761 15 13.5 15C13.2545 15 13.0504 14.8231 13.0081 14.5899L13 14.5V5.5C13 5.22386 13.2239 5 13.5 5Z" fill="accentColor"/></svg>)";

static const char* kFluentChapterPrev =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M13.8536 5.14645C13.68 4.97288 13.4106 4.9536 13.2157 5.08859L13.1464 5.14645L8.64645 9.64645C8.47288 9.82001 8.4536 10.0894 8.58859 10.2843L8.64645 10.3536L13.1464 14.8536C13.3417 15.0488 13.6583 15.0488 13.8536 14.8536C14.0271 14.68 14.0464 14.4106 13.9114 14.2157L13.8536 14.1464L9.70711 10L13.8536 5.85355C14.0488 5.65829 14.0488 5.34171 13.8536 5.14645Z" fill="currentColor"/><path d="M6 5C5.75454 5 5.55039 5.17688 5.50806 5.41012L5.5 5.5V14.5C5.5 14.7761 5.72386 15 6 15C6.24546 15 6.44961 14.8231 6.49194 14.5899L6.5 14.5V5.5C6.5 5.22386 6.27614 5 6 5Z" fill="accentColor"/></svg>)";

static const char* kFluentChevronDown =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M15.8537 7.64582C16.0493 7.84073 16.0499 8.15731 15.855 8.35292L10.39 13.8374C10.1751 14.0531 9.82574 14.0531 9.6108 13.8374L4.14582 8.35292C3.9509 8.15731 3.95147 7.84073 4.14708 7.64582C4.34269 7.4509 4.65927 7.45147 4.85418 7.64708L10.0004 12.8117L15.1466 7.64708C15.3415 7.45147 15.6581 7.4509 15.8537 7.64582Z" fill="currentColor"/></svg>)";

static const char* kFluentChevronUp =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M4.14708 12.3534C3.95147 12.1585 3.9509 11.8419 4.14582 11.6463L9.6108 6.16178C9.82574 5.94607 10.1751 5.94607 10.39 6.16178L15.855 11.6463C16.0499 11.8419 16.0493 12.1585 15.8537 12.3534C15.6581 12.5483 15.3415 12.5477 15.1466 12.3521L10.0004 7.18753L4.85418 12.3521C4.65927 12.5477 4.34269 12.5483 4.14708 12.3534Z" fill="currentColor"/></svg>)";

static const char* kFluentClose =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M4.08859 4.21569L4.14645 4.14645C4.32001 3.97288 4.58944 3.9536 4.78431 4.08859L4.85355 4.14645L10 9.293L15.1464 4.14645C15.32 3.97288 15.5894 3.9536 15.7843 4.08859L15.8536 4.14645C16.0271 4.32001 16.0464 4.58944 15.9114 4.78431L15.8536 4.85355L10.707 10L15.8536 15.1464C16.0271 15.32 16.0464 15.5894 15.9114 15.7843L15.8536 15.8536C15.68 16.0271 15.4106 16.0464 15.2157 15.9114L15.1464 15.8536L10 10.707L4.85355 15.8536C4.67999 16.0271 4.41056 16.0464 4.21569 15.9114L4.14645 15.8536C3.97288 15.68 3.9536 15.4106 4.08859 15.2157L4.14645 15.1464L9.293 10L4.14645 4.85355C3.97288 4.67999 3.9536 4.41056 4.08859 4.21569L4.14645 4.14645L4.08859 4.21569Z" fill="currentColor"/></svg>)";

static const char* kFluentCopy =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M7 7H5C3.89543 7 3 7.89543 3 9V15C3 16.1046 3.89543 17 5 17H9C10.1046 17 11 16.1046 11 15H12C12 16.6569 10.6569 18 9 18H5C3.34315 18 2 16.6569 2 15V9C2 7.34315 3.34315 6 5 6H7V7Z" fill="currentColor"/><path d="M15 2C16.6569 2 18 3.34315 18 5V11C18 12.6569 16.6569 14 15 14H11C9.34315 14 8 12.6569 8 11V5C8 3.34315 9.34315 2 11 2H15ZM11 3C9.89543 3 9 3.89543 9 5V11C9 12.1046 9.89543 13 11 13H15C16.1046 13 17 12.1046 17 11V5C17 3.89543 16.1046 3 15 3H11Z" fill="accentColor"/></svg>)";

static const char* kFluentEditAnnotations =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M17.1813 2.92689C16.029 1.71505 14.1046 1.69077 12.9222 2.87317L3.54735 12.2475C3.21952 12.5754 2.99198 12.9899 2.89142 13.4424L2.0138 17.3923C1.97672 17.5592 2.02748 17.7335 2.14838 17.8544C2.26928 17.9753 2.44356 18.026 2.61044 17.9889L6.53683 17.1157C7.00426 17.0118 7.43237 16.7767 7.77096 16.4381L17.129 7.08003C18.27 5.939 18.2932 4.09631 17.1813 2.92689ZM13.6293 3.58029C14.4142 2.79538 15.6917 2.8115 16.4566 3.61596C17.1947 4.39225 17.1793 5.61548 16.4218 6.37293L15.7506 7.04418L12.958 4.25155L13.6293 3.58029ZM12.2508 4.95864L15.0435 7.7513L7.06385 15.731C6.8597 15.9352 6.60158 16.0769 6.31975 16.1396L3.16044 16.8421L3.86762 13.6593C3.92692 13.3924 4.0611 13.148 4.25444 12.9547L12.2508 4.95864Z" fill="currentColor"/></svg>)";

static const char* kFluentEye =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M3.25909 11.6021C3.94254 8.32689 6.79437 6 10 6C13.2057 6 16.0574 8.32688 16.7409 11.6021C16.7974 11.8725 17.0622 12.0459 17.3325 11.9895C17.6029 11.933 17.7763 11.6682 17.7199 11.3979C16.9425 7.67312 13.6934 5 10 5C6.3066 5 3.05742 7.67311 2.28017 11.3979C2.22377 11.6682 2.39718 11.933 2.6675 11.9895C2.93782 12.0459 3.20268 11.8725 3.25909 11.6021Z" fill="currentColor"/><path d="M10 8C8.067 8 6.5 9.567 6.5 11.5C6.5 13.433 8.067 15 10 15C11.933 15 13.5 13.433 13.5 11.5C13.5 9.567 11.933 8 10 8ZM7.5 11.5C7.5 10.1193 8.61929 9 10 9C11.3807 9 12.5 10.1193 12.5 11.5C12.5 12.8807 11.3807 14 10 14C8.61929 14 7.5 12.8807 7.5 11.5Z" fill="accentColor"/></svg>)";

static const char* kFluentFileOpen =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M3.00026 5.5V12.1041L4.50091 9.50488C5.03681 8.57668 6.02719 8.00488 7.09898 8.00488L15.0003 8.00488V7.5C15.0003 6.67157 14.3287 6 13.5003 6H9.50026C9.36765 6 9.24047 5.94732 9.1467 5.85355L7.4396 4.14645C7.34583 4.05268 7.21865 4 7.08604 4H4.50026C3.67183 4 3.00026 4.67157 3.00026 5.5ZM4.28361 15.9845C4.35498 15.9947 4.42844 16 4.50373 16H13.9012C14.6157 16 15.276 15.6188 15.6332 15L17.7955 11.2549C18.3728 10.2549 17.6511 9.00488 16.4964 9.00488L7.09898 9.00488C6.38445 9.00488 5.7242 9.38608 5.36694 10.0049L3.20469 13.75C2.78223 14.4817 3.0553 15.3473 3.68462 15.7591C3.86197 15.8742 4.06517 15.9529 4.28361 15.9845ZM2.00026 14.4607V5.5C2.00026 4.11929 3.11955 3 4.50026 3H7.08604C7.48387 3 7.8654 3.15804 8.1467 3.43934L9.70736 5H13.5003C14.881 5 16.0003 6.11929 16.0003 7.5V8.00488H16.4964C18.4209 8.00488 19.6237 10.0882 18.6615 11.7549L16.4992 15.5C15.9633 16.4282 14.973 17 13.9012 17H4.50026C4.4378 17 4.37588 16.9977 4.31457 16.9932C3.75344 16.9527 3.26124 16.7329 2.87665 16.4011C2.36561 15.9642 2.03283 15.3249 2.00252 14.6073C2.00031 14.5586 1.99955 14.5097 2.00026 14.4607Z" fill="currentColor"/></svg>)";

static const char* kFluentHelpCircle =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M10 2C14.4183 2 18 5.58172 18 10C18 14.4183 14.4183 18 10 18C5.58172 18 2 14.4183 2 10C2 5.58172 5.58172 2 10 2ZM10 3C6.13401 3 3 6.13401 3 10C3 13.866 6.13401 17 10 17C13.866 17 17 13.866 17 10C17 6.13401 13.866 3 10 3ZM10 13.5C10.4142 13.5 10.75 13.8358 10.75 14.25C10.75 14.6642 10.4142 15 10 15C9.58579 15 9.25 14.6642 9.25 14.25C9.25 13.8358 9.58579 13.5 10 13.5ZM10 5.5C11.3807 5.5 12.5 6.61929 12.5 8C12.5 8.72959 12.1848 9.40774 11.6513 9.8771L11.4967 10.0024L11.2782 10.1655L11.1906 10.2372C11.1348 10.2851 11.0835 10.3337 11.0346 10.3859C10.6963 10.7464 10.5 11.2422 10.5 12C10.5 12.2761 10.2761 12.5 10 12.5C9.72386 12.5 9.5 12.2761 9.5 12C9.5 10.988 9.79312 10.2475 10.3054 9.70162C10.4165 9.5832 10.532 9.47988 10.6609 9.37874L10.9076 9.19439L11.0256 9.09468C11.325 8.81435 11.5 8.42206 11.5 8C11.5 7.17157 10.8284 6.5 10 6.5C9.17157 6.5 8.5 7.17157 8.5 8C8.5 8.27614 8.27614 8.5 8 8.5C7.72386 8.5 7.5 8.27614 7.5 8C7.5 6.61929 8.61929 5.5 10 5.5Z" fill="currentColor"/></svg>)";

static const char* kFluentHome =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M8.9975 2.38811C9.56767 1.87584 10.4323 1.87584 11.0025 2.38811L16.5025 7.32965C16.8191 7.61414 17 8.01977 17 8.44544V15.4996C17 16.328 16.3284 16.9996 15.5 16.9996H13C12.1716 16.9996 11.5 16.328 11.5 15.4996V11.9996C11.5 11.7234 11.2761 11.4996 11 11.4996H9C8.72386 11.4996 8.5 11.7234 8.5 11.9996V15.4996C8.5 16.328 7.82843 16.9996 7 16.9996H4.5C3.67157 16.9996 3 16.328 3 15.4996V8.44544C3 8.01977 3.18086 7.61414 3.4975 7.32965L8.9975 2.38811ZM10.3342 3.13197C10.1441 2.96122 9.85589 2.96122 9.66583 3.13197L4.16583 8.07351C4.06029 8.16834 4 8.30355 4 8.44544V15.4996C4 15.7757 4.22386 15.9996 4.5 15.9996H7C7.27614 15.9996 7.5 15.7757 7.5 15.4996V11.9996C7.5 11.1711 8.17157 10.4996 9 10.4996H11C11.8284 10.4996 12.5 11.1711 12.5 11.9996V15.4996C12.5 15.7757 12.7239 15.9996 13 15.9996H15.5C15.7761 15.9996 16 15.7757 16 15.4996V8.44544C16 8.30355 15.9397 8.16834 15.8342 8.07351L10.3342 3.13197Z" fill="currentColor"/></svg>)";

static const char* kFluentHomeList =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M2 4.5C2 4.22386 2.22386 4 2.5 4H13.5C13.7761 4 14 4.22386 14 4.5C14 4.77614 13.7761 5 13.5 5H2.5C2.22386 5 2 4.77614 2 4.5ZM2 14.5C2 14.2239 2.22386 14 2.5 14H12.5C12.7761 14 13 14.2239 13 14.5C13 14.7761 12.7761 15 12.5 15H2.5C2.22386 15 2 14.7761 2 14.5ZM2.5 9C2.22386 9 2 9.22386 2 9.5C2 9.77614 2.22386 10 2.5 10H17.5C17.7761 10 18 9.77614 18 9.5C18 9.22386 17.7761 9 17.5 9H2.5Z" fill="currentColor"/></svg>)";

static const char* kFluentHomeThumbnails =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M7.5 11C8.32843 11 9 11.6716 9 12.5V16.5C9 17.3284 8.32843 18 7.5 18H3.5C2.67157 18 2 17.3284 2 16.5V12.5C2 11.6716 2.67157 11 3.5 11H7.5ZM16.5 11C17.3284 11 18 11.6716 18 12.5V16.5C18 17.3284 17.3284 18 16.5 18H12.5C11.6716 18 11 17.3284 11 16.5V12.5C11 11.6716 11.6716 11 12.5 11H16.5ZM7.5 12H3.5C3.22386 12 3 12.2239 3 12.5V16.5C3 16.7761 3.22386 17 3.5 17H7.5C7.77614 17 8 16.7761 8 16.5V12.5C8 12.2239 7.77614 12 7.5 12ZM16.5 12H12.5C12.2239 12 12 12.2239 12 12.5V16.5C12 16.7761 12.2239 17 12.5 17H16.5C16.7761 17 17 16.7761 17 16.5V12.5C17 12.2239 16.7761 12 16.5 12ZM7.5 2C8.32843 2 9 2.67157 9 3.5V7.5C9 8.32843 8.32843 9 7.5 9H3.5C2.67157 9 2 8.32843 2 7.5V3.5C2 2.67157 2.67157 2 3.5 2H7.5ZM16.5 2C17.3284 2 18 2.67157 18 3.5V7.5C18 8.32843 17.3284 9 16.5 9H12.5C11.6716 9 11 8.32843 11 7.5V3.5C11 2.67157 11.6716 2 12.5 2H16.5ZM7.5 3H3.5C3.22386 3 3 3.22386 3 3.5V7.5C3 7.77614 3.22386 8 3.5 8H7.5C7.77614 8 8 7.77614 8 7.5V3.5C8 3.22386 7.77614 3 7.5 3ZM16.5 3H12.5C12.2239 3 12 3.22386 12 3.5V7.5C12 7.77614 12.2239 8 12.5 8H16.5C16.7761 8 17 7.77614 17 7.5V3.5C17 3.22386 16.7761 3 16.5 3Z" fill="currentColor"/></svg>)";

static const char* kFluentLayoutContinuous =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M6 3C4.34315 3 3 4.34315 3 6V14C3 15.6569 4.34315 17 6 17H14C15.6569 17 17 15.6569 17 14V6C17 4.34315 15.6569 3 14 3H6ZM4 6C4 4.89543 4.89543 4 6 4H14C15.1046 4 16 4.89543 16 6V9.5H4V6ZM4 10.5H16V14C16 15.1046 15.1046 16 14 16H6C4.89543 16 4 15.1046 4 14V10.5Z" fill="currentColor"/><rect x="4" y="9.5" width="12" height="1" fill="accentColor"/></svg>)";

static const char* kFluentLayoutSinglePage =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M6 2C4.89543 2 4 2.89543 4 4V16C4 17.1046 4.89543 18 6 18H14C15.1046 18 16 17.1046 16 16V7.41421C16 7.01639 15.842 6.63486 15.5607 6.35355L11.6464 2.43934C11.3651 2.15804 10.9836 2 10.5858 2H6ZM5 4C5 3.44772 5.44772 3 6 3H10V6.5C10 7.32843 10.6716 8 11.5 8H15V16C15 16.5523 14.5523 17 14 17H6C5.44772 17 5 16.5523 5 16V4Z" fill="currentColor"/><path d="M14.7929 7H11.5C11.2239 7 11 6.77614 11 6.5V3.20711L14.7929 7Z" fill="accentColor"/></svg>)";

static const char* kFluentOcr =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M4.5 3C3.67157 3 3 3.67157 3 4.5V6.5C3 6.77614 2.77614 7 2.5 7C2.22386 7 2 6.77614 2 6.5V4.5C2 3.11929 3.11929 2 4.5 2H6.5C6.77614 2 7 2.22386 7 2.5C7 2.77614 6.77614 3 6.5 3H4.5ZM4.5 17C3.67157 17 3 16.3284 3 15.5V13.5C3 13.2239 2.77614 13 2.5 13C2.22386 13 2 13.2239 2 13.5V15.5C2 16.8807 3.11929 18 4.5 18H6.5C6.77614 18 7 17.7761 7 17.5C7 17.2239 6.77614 17 6.5 17H4.5ZM17 4.5C17 3.67157 16.3284 3 15.5 3H13.5C13.2239 3 13 2.77614 13 2.5C13 2.22386 13.2239 2 13.5 2H15.5C16.8807 2 18 3.11929 18 4.5V6.5C18 6.77614 17.7761 7 17.5 7C17.2239 7 17 6.77614 17 6.5V4.5ZM15.5 17C16.3284 17 17 16.3284 17 15.5V13.5C17 13.2239 17.2239 13 17.5 13C17.7761 13 18 13.2239 18 13.5V15.5C18 16.8807 16.8807 18 15.5 18H13.5C13.2239 18 13 17.7761 13 17.5C13 17.2239 13.2239 17 13.5 17H15.5Z" fill="currentColor"/><path d="M6.5 6C6.22386 6 6 6.22386 6 6.5C6 6.77614 6.22386 7 6.5 7H13.5C13.7761 7 14 6.77614 14 6.5C14 6.22386 13.7761 6 13.5 6H6.5ZM6.5 9C6.22386 9 6 9.22386 6 9.5C6 9.77614 6.22386 10 6.5 10H13.5C13.7761 10 14 9.77614 14 9.5C14 9.22386 13.7761 9 13.5 9H6.5ZM6 12.5C6 12.2239 6.22386 12 6.5 12H10.5C10.7761 12 11 12.2239 11 12.5C11 12.7761 10.7761 13 10.5 13H6.5C6.22386 13 6 12.7761 6 12.5Z" fill="accentColor"/></svg>)";

static const char* kFluentPageNext =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M10.8371 3.13074C10.6332 2.94456 10.3169 2.95895 10.1307 3.16289C9.94456 3.36683 9.95895 3.68309 10.1629 3.86927L16.3307 9.5H2.5C2.22386 9.5 2 9.72386 2 10C2 10.2761 2.22386 10.5 2.5 10.5H16.3279L10.1629 16.1281C9.95895 16.3143 9.94456 16.6305 10.1307 16.8345C10.3169 17.0384 10.6332 17.0528 10.8371 16.8666L17.7535 10.5526C17.8934 10.4248 17.9732 10.2573 17.993 10.0841C17.9976 10.0568 18 10.0287 18 10C18 9.97313 17.9979 9.94675 17.9938 9.92103C17.9756 9.74512 17.8955 9.57446 17.7535 9.44478L10.8371 3.13074Z" fill="currentColor"/></svg>)";

static const char* kFluentPagePrev =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M9.15898 16.8666C9.36292 17.0528 9.67918 17.0384 9.86536 16.8345C10.0515 16.6305 10.0371 16.3143 9.8332 16.1281L3.66535 10.4974H17.4961C17.7722 10.4974 17.9961 10.2735 17.9961 9.99736C17.9961 9.72122 17.7722 9.49736 17.4961 9.49736H3.66824L9.8332 3.86927C10.0371 3.68309 10.0515 3.36684 9.86536 3.16289C9.67918 2.95895 9.36292 2.94456 9.15898 3.13074L2.24263 9.44478C2.10268 9.57254 2.02285 9.74008 2.00314 9.91323C1.99851 9.94058 1.99609 9.96869 1.99609 9.99736C1.99609 10.0242 1.99821 10.0506 2.00229 10.0763C2.02047 10.2522 2.10058 10.4229 2.24263 10.5526L9.15898 16.8666Z" fill="currentColor"/></svg>)";

static const char* kFluentPauseSpeaking =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M5 2C3.89543 2 3 2.89543 3 4V16C3 17.1046 3.89543 18 5 18H7C8.10457 18 9 17.1046 9 16V4C9 2.89543 8.10457 2 7 2H5ZM4 4C4 3.44772 4.44772 3 5 3H7C7.55228 3 8 3.44772 8 4V16C8 16.5523 7.55228 17 7 17H5C4.44772 17 4 16.5523 4 16V4ZM13 2C11.8954 2 11 2.89543 11 4V16C11 17.1046 11.8954 18 13 18H15C16.1046 18 17 17.1046 17 16V4C17 2.89543 16.1046 2 15 2H13ZM12 4C12 3.44772 12.4477 3 13 3H15C15.5523 3 16 3.44772 16 4V16C16 16.5523 15.5523 17 15 17H13C12.4477 17 12 16.5523 12 16V4Z" fill="currentColor"/></svg>)";

static const char* kFluentPin =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M10.1221 3.13715C10.7326 1.91616 12.3599 1.65208 13.3251 2.61737L17.382 6.67419C18.3472 7.63947 18.0832 9.26676 16.8622 9.87726L13.4037 11.6065C13.0751 11.7708 12.8183 12.0499 12.6818 12.391L11.2459 15.981C10.9792 16.6476 10.1179 16.8244 9.61027 16.3167L7 13.7064L3.70711 16.9993H3V16.2922L6.29289 12.9993L3.68262 10.3891C3.17498 9.88142 3.35177 9.02011 4.01834 8.75348L7.60829 7.3175C7.94939 7.18106 8.22855 6.92419 8.39285 6.5956L10.1221 3.13715ZM12.618 3.32447C12.1354 2.84183 11.3217 2.97387 11.0165 3.58437L9.28727 7.04282C9.01345 7.59046 8.54818 8.01858 7.97968 8.24598L4.38973 9.68196L10.3174 15.6096L11.7534 12.0197C11.9808 11.4512 12.4089 10.9859 12.9565 10.7121L16.415 8.98283C17.0255 8.67758 17.1575 7.86394 16.6749 7.3813L12.618 3.32447Z" fill="currentColor"/></svg>)";

static const char* kFluentPrint =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M5 4.5C5 3.67157 5.67157 3 6.5 3H13.5C14.3284 3 15 3.67157 15 4.5V5H15.5C16.8807 5 18 6.11929 18 7.5V12.5C18 13.3284 17.3284 14 16.5 14H15V15.5C15 16.3284 14.3284 17 13.5 17H6.5C5.67157 17 5 16.3284 5 15.5V14H3.5C2.67157 14 2 13.3284 2 12.5V7.5C2 6.11929 3.11929 5 4.5 5H5V4.5ZM6 5H14V4.5C14 4.22386 13.7761 4 13.5 4H6.5C6.22386 4 6 4.22386 6 4.5V5ZM5 13V11.5C5 10.6716 5.67157 10 6.5 10H13.5C14.3284 10 15 10.6716 15 11.5V13H16.5C16.7761 13 17 12.7761 17 12.5V7.5C17 6.67157 16.3284 6 15.5 6H4.5C3.67157 6 3 6.67157 3 7.5V12.5C3 12.7761 3.22386 13 3.5 13H5ZM6.5 11C6.22386 11 6 11.2239 6 11.5V15.5C6 15.7761 6.22386 16 6.5 16H13.5C13.7761 16 14 15.7761 14 15.5V11.5C14 11.2239 13.7761 11 13.5 11H6.5Z" fill="currentColor"/><rect x="7.5" y="12.2" width="5" height="0.9" rx="0.45" fill="accentColor"/><rect x="7.5" y="14" width="3.5" height="0.9" rx="0.45" fill="accentColor"/></svg>)";

static const char* kFluentRedo =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M15.003 2.5C15.003 2.22386 15.2269 2 15.503 2C15.7792 2 16.003 2.22386 16.003 2.5V7.4C16.003 7.73137 15.7344 8 15.403 8H10.503C10.2269 8 10.003 7.77614 10.003 7.5C10.003 7.22386 10.2269 7 10.503 7H14.097L10.6243 3.98124C8.95706 2.53191 6.43056 2.70858 4.98124 4.37584C3.53191 6.0431 3.70858 8.56959 5.37584 10.0189L13.5477 17.1226C13.7562 17.3038 13.7782 17.6196 13.5971 17.828C13.4159 18.0364 13.1001 18.0585 12.8917 17.8774L4.71978 10.7736C2.63571 8.96197 2.41487 5.80385 4.22653 3.71978C6.03818 1.63571 9.1963 1.41487 11.2804 3.22653L15.003 6.46259V2.5Z" fill="currentColor"/></svg>)";

static const char* kFluentRotateLeft =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M10 3C13.866 3 17 6.13401 17 10C17 10.2761 16.7761 10.5 16.5 10.5C16.2239 10.5 16 10.2761 16 10C16 6.68629 13.3137 4 10 4C6.68629 4 4 6.68629 4 10C4 12.2198 5.20783 14.1538 7 15.1914V13C7 12.7239 7.22386 12.5 7.5 12.5C7.77614 12.5 8 12.7239 8 13V16.5C8 16.7761 7.77614 17 7.5 17H4C3.72386 17 3.5 16.7761 3.5 16.5C3.5 16.2239 3.72386 16 4 16H6.39746C4.36225 14.776 3 12.548 3 10C3 6.13401 6.13401 3 10 3Z" fill="currentColor"/><path d="M10 8C11.1046 8 12 8.89543 12 10C12 11.1046 11.1046 12 10 12C8.89543 12 8 11.1046 8 10C8 8.89543 8.89543 8 10 8ZM10 9C9.44772 9 9 9.44772 9 10C9 10.5523 9.44772 11 10 11C10.5523 11 11 10.5523 11 10C11 9.44772 10.5523 9 10 9Z" fill="accentColor"/></svg>)";

static const char* kFluentRotateRight =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M10 3C13.866 3 17 6.13401 17 10C17 12.548 15.6378 14.776 13.6025 16H16C16.2761 16 16.5 16.2239 16.5 16.5C16.5 16.7761 16.2761 17 16 17H12.5C12.2239 17 12 16.7761 12 16.5V13C12 12.7239 12.2239 12.5 12.5 12.5C12.7761 12.5 13 12.7239 13 13V15.1914C14.7922 14.1538 16 12.2198 16 10C16 6.68629 13.3137 4 10 4C6.68629 4 4 6.68629 4 10C4 10.2761 3.77614 10.5 3.5 10.5C3.22386 10.5 3 10.2761 3 10C3 6.13401 6.13401 3 10 3Z" fill="currentColor"/><path d="M10 8C11.1046 8 12 8.89543 12 10C12 11.1046 11.1046 12 10 12C8.89543 12 8 11.1046 8 10C8 8.89543 8.89543 8 10 8ZM10 9C9.44772 9 9 9.44772 9 10C9 10.5523 9.44772 11 10 11C10.5523 11 11 10.5523 11 10C11 9.44772 10.5523 9 10 9Z" fill="accentColor"/></svg>)";

static const char* kFluentSave =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M3 5C3 3.89543 3.89543 3 5 3H13.3787C13.9091 3 14.4178 3.21071 14.7929 3.58579L16.4142 5.20711C16.7893 5.58218 17 6.09089 17 6.62132V15C17 16.1046 16.1046 17 15 17H5C3.89543 17 3 16.1046 3 15V5ZM5 4C4.44772 4 4 4.44772 4 5V15C4 15.5523 4.44772 16 5 16L5 11.5C5 10.6716 5.67157 10 6.5 10H13.5C14.3284 10 15 10.6716 15 11.5V16C15.5523 16 16 15.5523 16 15V6.62132C16 6.3561 15.8946 6.10175 15.7071 5.91421L14.0858 4.29289C13.8983 4.10536 13.6439 4 13.3787 4L13 4V6.5C13 7.32843 12.3284 8 11.5 8L7.5 8C6.67157 8 6 7.32843 6 6.5L6 4H5ZM7 4L7 6.5C7 6.77614 7.22386 7 7.5 7L11.5 7C11.7761 7 12 6.77614 12 6.5V4L7 4ZM14 16V11.5C14 11.2239 13.7761 11 13.5 11H6.5C6.22386 11 6 11.2239 6 11.5V16H14Z" fill="currentColor"/><path d="M6.5 4V6.5C6.5 7.05228 6.94772 7.5 7.5 7.5H11.5C12.0523 7.5 12.5 7.05228 12.5 6.5V4" stroke="accentColor" stroke-width="1"/></svg>)";

static const char* kFluentSaveToNewFile =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M15.5001 2.00011C16.8808 2.00011 18.0001 3.11939 18.0001 4.50011V13.5001C18.0001 14.8808 16.8808 16.0001 15.5001 16.0001H6.50014C5.11942 16.0001 4.00014 14.8808 4.00014 13.5001V4.50011C4.00014 3.1194 5.11942 2.00011 6.50014 2.00011H15.5001ZM17.0001 4.50011C17.0001 3.67168 16.3286 3.00011 15.5001 3.00011H6.50014C5.67171 3.00011 5.00014 3.67168 5.00014 4.50011V13.5001C5.00014 14.3285 5.67171 15.0001 6.50014 15.0001H15.5001C16.3286 15.0001 17.0001 14.3285 17.0001 13.5001V4.50011ZM12.4999 17.9999C13.4535 17.9999 14.3181 17.6185 14.9494 16.9999H5.49986C4.11915 16.9999 2.99986 15.8806 2.99986 14.4999V5.0504C2.38127 5.68167 1.99986 6.54624 1.99986 7.49989V14.4999C1.99986 16.4329 3.56687 17.9999 5.49986 17.9999H12.4999Z" fill="currentColor"/><path d="M10.5001 6.50011C10.5001 6.22396 10.724 6.00011 11.0001 6.00011C11.2763 6.00011 11.5001 6.22396 11.5001 6.50011V8.50011H13.5001C13.7763 8.50011 14.0001 8.72396 14.0001 9.00011C14.0001 9.27625 13.7763 9.50011 13.5001 9.50011H11.5001V11.5001C11.5001 11.7762 11.2763 12.0001 11.0001 12.0001C10.724 12.0001 10.5001 11.7762 10.5001 11.5001V9.50011H8.50014C8.22399 9.50011 8.00014 9.27625 8.00014 9.00011C8.00014 8.72396 8.22399 8.50011 8.50014 8.50011H10.5001V6.50011Z" fill="accentColor"/></svg>)";

static const char* kFluentSearch =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M13.7291 14.4362C12.5924 15.411 11.115 16 9.5 16C5.91015 16 3 13.0899 3 9.5C3 5.91015 5.91015 3 9.5 3C13.0899 3 16 5.91015 16 9.5C16 11.115 15.411 12.5924 14.4361 13.7292L17.8535 17.1465C18.0487 17.3417 18.0487 17.6583 17.8535 17.8536C17.6799 18.0271 17.4105 18.0464 17.2156 17.9114L17.1464 17.8536L13.7291 14.4362ZM13.0196 13.7266C13.276 13.5128 13.5127 13.2761 13.7265 13.0197C14.5216 12.0659 15 10.8388 15 9.5C15 6.46243 12.5376 4 9.5 4C6.46243 4 4 6.46243 4 9.5C4 12.5376 6.46243 15 9.5 15C10.8388 15 12.0658 14.5217 13.0196 13.7266Z" fill="currentColor"/></svg>)";

static const char* kFluentSidebar =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M15 4C16.6569 4 18 5.34315 18 7V13C18 14.6569 16.6569 16 15 16H5C3.34315 16 2 14.6569 2 13V7C2 5.34315 3.34315 4 5 4H15ZM8.5 15H15C16.1046 15 17 14.1046 17 13V7C17 5.89543 16.1046 5 15 5H8.5V15ZM5 5C3.89543 5 3 5.89543 3 7V13C3 14.1046 3.89543 15 5 15H7.5V5H5Z" fill="currentColor"/><rect x="7.5" y="5" width="1" height="10" fill="accentColor"/></svg>)";

static const char* kFluentSidebarBookmarks =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M4 4.5C4 3.11929 5.11929 2 6.5 2H13.5C14.8807 2 16 3.11929 16 4.5V17.5C16 17.6881 15.8945 17.8602 15.7269 17.9456C15.5593 18.0309 15.358 18.015 15.2059 17.9044L10 14.1182L4.79409 17.9044C4.64199 18.015 4.4407 18.0309 4.27311 17.9456C4.10553 17.8602 4 17.6881 4 17.5V4.5ZM6.5 3C5.67157 3 5 3.67157 5 4.5V16.5181L9.70592 13.0956C9.88124 12.9681 10.1188 12.9681 10.2941 13.0956L15 16.5181V4.5C15 3.67157 14.3284 3 13.5 3H6.5Z" fill="currentColor"/></svg>)";

static const char* kFluentSidebarFavorites =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M9.10433 2.89923C9.47114 2.15598 10.531 2.15599 10.8978 2.89923L12.8282 6.81073L17.1448 7.43797C17.9651 7.55715 18.2926 8.56513 17.699 9.14366L14.5755 12.1883L15.3129 16.4875C15.453 17.3044 14.5956 17.9274 13.8619 17.5417L10.0011 15.5119L6.14018 17.5417C5.40655 17.9274 4.54913 17.3044 4.68924 16.4875L5.4266 12.1883L2.30308 9.14366C1.70956 8.56512 2.03708 7.55715 2.8573 7.43797L7.17389 6.81073L9.10433 2.89923ZM10.0011 3.3418L8.07062 7.25329C7.92496 7.54844 7.6434 7.75301 7.31769 7.80034L3.00109 8.42757L6.12461 11.4722C6.3603 11.702 6.46784 12.033 6.41221 12.3574L5.67484 16.6565L9.53572 14.6267C9.82705 14.4736 10.1751 14.4736 10.4664 14.6267L14.3273 16.6565L13.5899 12.3574C13.5343 12.033 13.6418 11.702 13.8775 11.4722L17.001 8.42757L12.6844 7.80034C12.3587 7.75301 12.0772 7.54844 11.9315 7.25329L10.0011 3.3418Z" fill="currentColor"/></svg>)";

static const char* kFluentSidebarLayers =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M10.5045 3.11661C10.1924 2.93379 9.80585 2.93379 9.49372 3.11661L3.48483 6.63608C2.82456 7.02281 2.82557 7.97759 3.48667 8.36292L9.49556 11.8652C9.80676 12.0466 10.1915 12.0466 10.5027 11.8652L16.5116 8.36292C17.1727 7.97759 17.1737 7.02281 16.5134 6.63608L10.5045 3.11661ZM9.49372 4.27551C9.80585 4.09269 10.1924 4.09269 10.5045 4.27551L16.008 7.49896L10.5027 10.7078C10.1915 10.8892 9.80676 10.8892 9.49556 10.7078L3.99023 7.49896L9.49372 4.27551Z" fill="currentColor"/><path d="M3.07073 9.65002L9.50875 13.2725C9.81322 13.4438 10.185 13.4438 10.4895 13.2725L16.9275 9.65004C17.1145 10.0883 16.9757 10.6395 16.5116 10.91L10.5027 14.4123C10.1915 14.5937 9.80676 14.5937 9.49556 14.4123L3.48667 10.91C3.02254 10.6395 2.88376 10.0883 3.07073 9.65002ZM3.07073 12.103L9.50875 15.7254C9.81322 15.8967 10.185 15.8967 10.4895 15.7254L16.9275 12.103C17.1145 12.5412 16.9757 13.0924 16.5116 13.3629L10.5027 16.8653C10.1915 17.0467 9.80676 17.0467 9.49556 16.8653L3.48667 13.3629C3.02254 13.0924 2.88376 12.5412 3.07073 12.103Z" fill="accentColor"/></svg>)";

static const char* kFluentSidebarSignatures =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M12.0215 2.77165C12.9761 1.817 14.5239 1.817 15.4786 2.77166C16.4332 3.72631 16.4332 5.27411 15.4786 6.22876L14.2071 7.50023L14.2929 7.58603C15.0739 8.36708 15.0739 9.63341 14.2929 10.4145L12.8536 11.8538C12.6583 12.0491 12.3417 12.0491 12.1464 11.8538C11.9512 11.6585 11.9512 11.342 12.1464 11.1467L13.5858 9.70735C13.9763 9.31683 13.9763 8.68366 13.5858 8.29314L13.5 8.20734L6.85356 14.8538C6.78948 14.9178 6.70919 14.9633 6.62128 14.9853L2.62128 15.9853C2.44424 16.0295 2.25714 15.9738 2.13315 15.8399C2.00916 15.706 1.96796 15.5152 2.02567 15.3421L3.27567 11.5921C3.30022 11.5185 3.34157 11.4515 3.39646 11.3967L12.0215 2.77165ZM14.7715 3.47876C14.2073 2.91463 13.2927 2.91463 12.7286 3.47876L4.18703 12.0203L3.26238 14.7942L6.24439 14.0487L14.7715 5.52165C15.3356 4.95752 15.3356 4.04289 14.7715 3.47876Z" fill="currentColor"/><path d="M3.21723 16.8671C3.23411 16.8796 3.25117 16.8921 3.2684 16.9047C4.01112 17.4448 5.11223 18.0003 6.49999 18.0003C7.24299 18.0003 7.92358 17.7403 8.52866 17.3957C9.13152 17.0524 9.69205 16.6057 10.1903 16.2009L10.3073 16.1057C10.7711 15.7283 11.1686 15.4049 11.5351 15.1889C11.9383 14.9513 12.1792 14.9205 12.3419 14.9747C12.607 15.0631 12.7585 15.2675 13.021 16.1439C13.1084 16.4356 13.2643 16.7547 13.4924 17.0109C13.7209 17.2677 14.0609 17.5004 14.5 17.5004C14.9742 17.5004 15.4432 17.2722 15.8054 17.0586C16.044 16.9178 16.3005 16.7415 16.5084 16.5985C16.6106 16.5282 16.7012 16.4659 16.7721 16.4199C17.0401 16.2461 17.2659 16.1336 17.4205 16.0658C17.4977 16.032 17.557 16.0093 17.5948 15.9958C17.6136 15.989 17.6271 15.9846 17.6346 15.9821L17.6415 15.98C17.9053 15.9022 18.0569 15.6257 17.9802 15.3612C17.9034 15.096 17.6251 14.9436 17.3599 15.0205L17.3587 15.0208L17.3561 15.0216L17.3489 15.0237L17.3275 15.0305C17.3101 15.0361 17.2866 15.044 17.2575 15.0544C17.1993 15.0753 17.1184 15.1064 17.0189 15.15C16.82 15.2372 16.5458 15.3748 16.2279 15.5809C16.1107 15.6569 15.9986 15.7344 15.8856 15.8125C15.7007 15.9403 15.5131 16.07 15.2974 16.1972C14.9559 16.3986 14.6869 16.5004 14.5 16.5004C14.4391 16.5004 14.3501 16.4705 14.2393 16.346C14.1279 16.2208 14.0338 16.04 13.979 15.8569C13.739 15.0559 13.4795 14.2999 12.6581 14.0261C12.0707 13.8302 11.4992 14.0494 11.0274 14.3274C10.5919 14.584 10.1348 14.9564 9.68987 15.3188L9.5597 15.4248C9.05793 15.8324 8.55597 16.2294 8.03382 16.5267C7.5139 16.8228 7.007 17.0003 6.49999 17.0003C5.75399 17.0003 5.10397 16.8003 4.56599 16.5299L3.21723 16.8671ZM17.5 15.5004C17.3608 15.0202 17.36 15.0204 17.3599 15.0205L17.5 15.5004Z" fill="accentColor"/></svg>)";

static const char* kFluentSpeak =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M11.9961 3.00588C11.9961 2.13286 10.9558 1.67903 10.3159 2.27288L6.44369 5.86626C6.35122 5.95208 6.22973 5.99976 6.10358 5.99976H3.49609C2.66767 5.99976 1.99609 6.67134 1.99609 7.49976V12.4998C1.99609 13.3282 2.66767 13.9998 3.49609 13.9998H6.10358C6.22973 13.9998 6.35122 14.0474 6.44369 14.1333L10.3159 17.7266C10.9558 18.3205 11.9961 17.8667 11.9961 16.9936V3.00588ZM7.12392 6.59927L10.9961 3.00588V16.9936L7.12392 13.4003C6.84651 13.1428 6.48204 12.9998 6.10358 12.9998H3.49609C3.21995 12.9998 2.99609 12.7759 2.99609 12.4998V7.49976C2.99609 7.22362 3.21995 6.99976 3.49609 6.99976H6.10358C6.48204 6.99976 6.84651 6.8567 7.12392 6.59927Z" fill="currentColor"/><path d="M15.2557 4.62735C15.4614 4.44308 15.7775 4.46042 15.9617 4.66609C18.678 7.69768 18.678 12.3018 15.9618 15.3334C15.7775 15.5391 15.4614 15.5564 15.2557 15.3721C15.0501 15.1879 15.0327 14.8718 15.217 14.6661C17.5929 12.0143 17.5929 7.98519 15.217 5.3334C15.0327 5.12773 15.05 4.81162 15.2557 4.62735ZM14.0804 12.933C13.8412 12.7952 13.7589 12.4894 13.8967 12.2502C14.6729 10.9026 14.7284 9.19135 13.8961 7.74967C13.758 7.51052 13.8399 7.20473 14.0791 7.06665C14.3182 6.92858 14.624 7.01052 14.7621 7.24967C15.7801 9.01294 15.7103 11.1052 14.7633 12.7493C14.6254 12.9886 14.3197 13.0708 14.0804 12.933Z" fill="accentColor"/></svg>)";

static const char* kFluentTranslate =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M4.07616 4.216C4.78409 4.00865 5.77942 3.88423 6.92028 4.21615L6.92136 4.21646C7.93342 4.51338 8.48142 5.11649 8.7532 5.78452C9.00595 6.40578 9.0058 7.05428 9.0057 7.4461L9.0057 12.4995C9.0057 12.7757 8.78184 13.0002 8.5057 13.0002C8.22956 13.0002 8.0057 12.7764 8.0057 12.5002V11.9667C7.69572 12.1596 7.3403 12.3542 6.9599 12.5214C6.18016 12.8641 5.22351 13.1232 4.31803 12.9351C3.14925 12.6922 2.35713 11.8255 2.07014 10.8532C1.78345 9.88206 1.98877 8.75035 2.87738 8.01127C3.8874 7.1712 5.04808 6.96481 6.08385 7.00769C6.79336 7.03706 7.46199 7.18432 8.00531 7.33268C8.0026 6.95776 7.98173 6.54187 7.82692 6.16136C7.66747 5.76943 7.35305 5.38541 6.64043 5.17619C5.72242 4.90922 4.92619 5.00904 4.35724 5.17568C4.07228 5.25915 3.84612 5.35897 3.69373 5.43629C3.6177 5.47488 3.56057 5.50759 3.52423 5.52943C3.50608 5.54034 3.49318 5.54851 3.48576 5.55329L3.4788 5.55784L3.47963 5.55727C3.25207 5.71337 2.94134 5.65539 2.78502 5.42792C2.62863 5.20033 2.68634 4.88905 2.91393 4.73266L2.91566 4.73147L2.91797 4.72991L2.92429 4.72566L2.9437 4.71295C2.95962 4.70268 2.98147 4.68893 3.00903 4.67236C3.0641 4.63926 3.14215 4.59481 3.24121 4.54454C3.439 4.44417 3.72264 4.31954 4.07616 4.216ZM6.04249 8.00683C5.16917 7.97067 4.27958 8.14569 3.51683 8.7801C2.98777 9.22013 2.83491 9.91188 3.02922 10.5701C3.22322 11.2273 3.75127 11.7959 4.52148 11.956C5.12729 12.0819 5.85264 11.9157 6.55757 11.6059C7.13927 11.3503 7.65814 11.0184 8.0057 10.7572V8.3723C7.44769 8.20924 6.76366 8.03669 6.04249 8.00683ZM14.4703 6.66698C14.5624 6.40666 14.4261 6.12094 14.1657 6.02879C13.9054 5.93665 13.6197 6.07298 13.5276 6.3333C13.3506 6.83322 13.1599 7.55456 13.056 7.97565C12.5635 8.00784 12.0627 8.0094 11.5326 7.97366C11.2571 7.95508 11.0186 8.16337 11.0001 8.43889C10.9815 8.7144 11.1898 8.95281 11.4653 8.97139C11.9397 9.00338 12.392 9.00767 12.8326 8.98903C12.7193 9.55906 12.6381 10.0735 12.5842 10.5405C11.418 11.1179 10.6646 11.9649 10.2849 12.8413C9.84301 13.8612 9.88857 15.0054 10.5334 15.6943C10.9624 16.1518 11.5936 16.2162 12.1699 16.0836C12.5899 15.987 13.0274 15.7795 13.4474 15.4803C13.4771 15.5464 13.506 15.6139 13.5343 15.685C13.6364 15.9416 13.9272 16.0668 14.1838 15.9647C14.4404 15.8626 14.5656 15.5718 14.4635 15.3153C14.3952 15.1437 14.312 14.9657 14.2284 14.7927C15.0204 13.9467 15.6823 12.7238 15.9123 11.1865C16.677 11.4493 17.1868 11.9841 17.4051 12.5738C17.7907 13.6148 17.3699 15.1215 15.296 16.0432C15.0436 16.1554 14.93 16.4508 15.0421 16.7032C15.1543 16.9555 15.4498 17.0692 15.7021 16.957C18.1281 15.8788 18.9573 13.8855 18.3429 12.2265C17.9775 11.24 17.1386 10.4785 15.9973 10.1688C15.9985 10.1129 15.999 10.0567 15.999 10.0001C15.999 9.72398 15.7752 9.50012 15.499 9.50012C15.2229 9.50012 14.999 9.72398 14.999 10.0001L14.999 10.0209C14.5732 10.0057 14.1196 10.0461 13.6445 10.1503C13.7008 9.77096 13.7753 9.35666 13.8711 8.90296C14.6095 8.81302 15.3384 8.66633 16.1118 8.48722C16.3808 8.42491 16.5483 8.15631 16.486 7.88729C16.4237 7.61827 16.1551 7.4507 15.8861 7.51301C15.2659 7.65666 14.6871 7.77599 14.1172 7.8606C14.2176 7.47722 14.3495 7.008 14.4703 6.66698ZM11.2025 13.2388C11.4264 12.7221 11.843 12.1822 12.5004 11.7412C12.4893 12.3744 12.5399 12.8997 12.6307 13.3532C12.7266 13.8325 12.8652 14.2201 13.0115 14.5578C12.6305 14.8572 12.2572 15.0374 11.9457 15.1091C11.5618 15.1974 11.3567 15.1101 11.2632 15.0106C10.9875 14.7161 10.8536 14.044 11.2025 13.2388ZM14.9265 11.0164C14.7584 12.1667 14.3154 13.0957 13.7802 13.7798C13.715 13.5914 13.6572 13.3869 13.6112 13.1569C13.514 12.6711 13.4657 12.0546 13.5244 11.2222C13.5641 11.2074 13.6044 11.1929 13.6451 11.1787C14.1105 11.0561 14.5384 11.0069 14.9265 11.0164Z" fill="currentColor"/></svg>)";

static const char* kFluentTrash =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M8.5 4H11.5C11.5 3.17157 10.8284 2.5 10 2.5C9.17157 2.5 8.5 3.17157 8.5 4ZM7.5 4C7.5 2.61929 8.61929 1.5 10 1.5C11.3807 1.5 12.5 2.61929 12.5 4H17.5C17.7761 4 18 4.22386 18 4.5C18 4.77614 17.7761 5 17.5 5H16.4456L15.2521 15.3439C15.0774 16.8576 13.7957 18 12.2719 18H7.72813C6.20431 18 4.92256 16.8576 4.7479 15.3439L3.55437 5H2.5C2.22386 5 2 4.77614 2 4.5C2 4.22386 2.22386 4 2.5 4H7.5ZM5.74131 15.2292C5.85775 16.2384 6.71225 17 7.72813 17H12.2719C13.2878 17 14.1422 16.2384 14.2587 15.2292L15.439 5H4.56101L5.74131 15.2292Z" fill="currentColor"/><path d="M8.5 7.5C8.77614 7.5 9 7.72386 9 8V14C9 14.2761 8.77614 14.5 8.5 14.5C8.22386 14.5 8 14.2761 8 14V8C8 7.72386 8.22386 7.5 8.5 7.5ZM12 8C12 7.72386 11.7761 7.5 11.5 7.5C11.2239 7.5 11 7.72386 11 8V14C11 14.2761 11.2239 14.5 11.5 14.5C11.7761 14.5 12 14.2761 12 14V8Z" fill="accentColor"/></svg>)";

static const char* kFluentUndo =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M5 2.5C5 2.22386 4.77614 2 4.5 2C4.22386 2 4 2.22386 4 2.5V7.4C4 7.73137 4.26863 8 4.6 8H9.5C9.77614 8 10 7.77614 10 7.5C10 7.22386 9.77614 7 9.5 7H5.90603L9.37872 3.98124C11.046 2.53191 13.5725 2.70858 15.0218 4.37584C16.4711 6.0431 16.2945 8.56959 14.6272 10.0189L6.45529 17.1226C6.24688 17.3038 6.2248 17.6196 6.40596 17.828C6.58713 18.0364 6.90294 18.0585 7.11135 17.8774L15.2833 10.7736C17.3673 8.96197 17.5882 5.80385 15.7765 3.71978C13.9648 1.63571 10.8067 1.41487 8.72266 3.22653L5 6.46259V2.5Z" fill="currentColor"/></svg>)";

static const char* kFluentZoomIn =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M8.5 2C12.0899 2 15 4.91015 15 8.5C15 10.115 14.4114 11.5927 13.4365 12.7295L16.8535 16.1465C17.0487 16.3417 17.0487 16.6583 16.8535 16.8535C16.68 17.0271 16.4107 17.0461 16.2158 16.9111L16.1465 16.8535L12.7295 13.4365C11.5927 14.4114 10.115 15 8.5 15C4.91015 15 2 12.0899 2 8.5C2 4.91015 4.91015 2 8.5 2ZM8.5 3C5.46243 3 3 5.46243 3 8.5C3 11.5376 5.46243 14 8.5 14C9.83877 14 11.0658 13.5216 12.0195 12.7266C12.276 12.5128 12.5128 12.276 12.7266 12.0195C13.5216 11.0658 14 9.83877 14 8.5C14 5.46243 11.5376 3 8.5 3Z" fill="currentColor"/><path d="M8.5 5.5C8.77614 5.5 9 5.72386 9 6V8H11C11.2761 8 11.5 8.22386 11.5 8.5C11.5 8.77614 11.2761 9 11 9H9V11C9 11.2761 8.77614 11.5 8.5 11.5C8.22386 11.5 8 11.2761 8 11V9H6C5.72386 9 5.5 8.77614 5.5 8.5C5.5 8.22386 5.72386 8 6 8H8V6C8 5.72386 8.22386 5.5 8.5 5.5Z" fill="accentColor"/></svg>)";

static const char* kFluentZoomOut =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M8.5 2C12.0899 2 15 4.91015 15 8.5C15 10.115 14.4114 11.5927 13.4365 12.7295L16.8535 16.1465C17.0487 16.3417 17.0487 16.6583 16.8535 16.8535C16.68 17.0271 16.4107 17.0461 16.2158 16.9111L16.1465 16.8535L12.7295 13.4365C11.5927 14.4114 10.115 15 8.5 15C4.91015 15 2 12.0899 2 8.5C2 4.91015 4.91015 2 8.5 2ZM8.5 3C5.46243 3 3 5.46243 3 8.5C3 11.5376 5.46243 14 8.5 14C9.83877 14 11.0658 13.5216 12.0195 12.7266C12.276 12.5128 12.5128 12.276 12.7266 12.0195C13.5216 11.0658 14 9.83877 14 8.5C14 5.46243 11.5376 3 8.5 3Z" fill="currentColor"/><path d="M11 8C11.2761 8 11.5 8.22386 11.5 8.5C11.5 8.77614 11.2761 9 11 9H6C5.72386 9 5.5 8.77614 5.5 8.5C5.5 8.22386 5.72386 8 6 8H11Z" fill="accentColor"/></svg>)";

static const char* kFluentAnnotCaret =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M10 9C10.1326 9.00003 10.2598 9.05275 10.3535 9.14649L15.8535 14.6465C16.0487 14.8417 16.0487 15.1583 15.8535 15.3535C15.6583 15.5488 15.3418 15.5488 15.1465 15.3535L10 10.207L4.85351 15.3535C4.65825 15.5488 4.34174 15.5488 4.14648 15.3535C3.95121 15.1583 3.95121 14.8418 4.14648 14.6465L9.64649 9.14649C9.74024 9.05278 9.86744 9 10 9ZM10 4C10.1326 4.00003 10.2598 4.05274 10.3535 4.14648L15.8535 9.64649C16.0487 9.84172 16.0487 10.1583 15.8535 10.3535C15.6583 10.5488 15.3418 10.5488 15.1465 10.3535L10 5.20703L4.85351 10.3535C4.65825 10.5488 4.34174 10.5488 4.14648 10.3535C3.95121 10.1583 3.95121 9.84175 4.14648 9.64649L9.64649 4.14648C9.74024 4.05278 9.86744 4 10 4Z" fill="currentColor"/></svg>)";
static const char* kFluentAnnotCircle =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M10 3C6.13401 3 3 6.13401 3 10C3 13.866 6.13401 17 10 17C13.866 17 17 13.866 17 10C17 6.13401 13.866 3 10 3ZM2 10C2 5.58172 5.58172 2 10 2C14.4183 2 18 5.58172 18 10C18 14.4183 14.4183 18 10 18C5.58172 18 2 14.4183 2 10Z" fill="currentColor"/></svg>)";
static const char* kFluentAnnotComment =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M10.4809 13.8423H15.4C16.2962 13.8423 17 13.1288 17 12.2764V5.56582C17 4.71348 16.2962 4 15.4 4H4.6C3.70383 4 3 4.71348 3 5.56582V12.2764C3 13.1288 3.70383 13.8423 4.6 13.8423H6.19908L6.2 17L6.20346 16.9997L6.20502 16.9988L10.4809 13.8423ZM6.79895 17.8034C6.35668 18.1298 5.73 18.0406 5.39921 17.6042C5.26989 17.4335 5.2 17.2262 5.2 17.0133L5.19937 14.8423H4.6C3.16406 14.8423 2 13.6935 2 12.2764V5.56582C2 4.14876 3.16406 3 4.6 3H15.4C16.8359 3 18 4.14876 18 5.56582V12.2764C18 13.6935 16.8359 14.8423 15.4 14.8423H10.81L6.79895 17.8034Z" fill="currentColor"/></svg>)";
static const char* kFluentAnnotFileAttachment =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M4.82816 10.4848L10.485 4.8279C11.6566 3.65633 13.5561 3.65633 14.7277 4.8279C15.8992 5.99947 15.8992 7.89897 14.7277 9.07054L8.01014 15.7881C7.42436 16.3738 6.47461 16.3738 5.88882 15.7881C5.30304 15.2023 5.30304 14.2525 5.88882 13.6667L11.8992 7.65633C12.0945 7.46106 12.0945 7.14448 11.8992 6.94922C11.704 6.75396 11.3874 6.75396 11.1921 6.94922L5.18172 12.9596C4.20541 13.9359 4.20541 15.5189 5.18172 16.4952C6.15803 17.4715 7.74094 17.4715 8.71725 16.4952L15.4348 9.77765C16.9969 8.21555 16.9969 5.68289 15.4348 4.12079C13.8727 2.55869 11.34 2.55869 9.77791 4.12079L4.12106 9.77765C3.92579 9.97291 3.92579 10.2895 4.12106 10.4848C4.31632 10.68 4.6329 10.68 4.82816 10.4848Z" fill="currentColor"/></svg>)";
static const char* kFluentAnnotFreeText =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M6.5 6C6.22386 6 6 6.22386 6 6.5C6 6.77614 6.22386 7 6.5 7H13.5C13.7761 7 14 6.77614 14 6.5C14 6.22386 13.7761 6 13.5 6H6.5ZM6 9.5C6 9.22386 6.22386 9 6.5 9H10.5C10.7761 9 11 9.22386 11 9.5C11 9.77614 10.7761 10 10.5 10H6.5C6.22386 10 6 9.77614 6 9.5ZM6.5 12C6.22386 12 6 12.2239 6 12.5C6 12.7761 6.22386 13 6.5 13H13.5C13.7761 13 14 12.7761 14 12.5C14 12.2239 13.7761 12 13.5 12H6.5ZM17 5.5C17 4.11929 15.8807 3 14.5 3H5.5C4.11929 3 3 4.11929 3 5.5V14.5C3 15.8807 4.11929 17 5.5 17H14.5C15.8807 17 17 15.8807 17 14.5V5.5ZM5.5 4H14.5C15.3284 4 16 4.67157 16 5.5V14.5C16 15.3284 15.3284 16 14.5 16H5.5C4.67157 16 4 15.3284 4 14.5V5.5C4 4.67157 4.67157 4 5.5 4Z" fill="currentColor"/></svg>)";
static const char* kFluentAnnotHighlight =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M3.5 2C3.77614 2 4 2.22386 4 2.5V6.5C4 6.77614 4.22386 7 4.5 7H15.5C15.7761 7 16 6.77614 16 6.5V2.5C16 2.22386 16.2239 2 16.5 2C16.7761 2 17 2.22386 17 2.5V6.5C17 7.15311 16.5826 7.70873 16 7.91465V9C16 10.1046 15.1046 11 14 11V13.0729C14 13.8305 13.572 14.523 12.8944 14.8618L6.72361 17.9472C6.56861 18.0247 6.38454 18.0164 6.23713 17.9253C6.08973 17.8342 6 17.6733 6 17.5V11C4.89543 11 4 10.1046 4 9V7.91465C3.4174 7.70873 3 7.15311 3 6.5V2.5C3 2.22386 3.22386 2 3.5 2ZM5 8V9C5 9.55228 5.44772 10 6 10H14C14.5523 10 15 9.55228 15 9V8H5ZM7 11V16.691L12.4472 13.9674C12.786 13.798 13 13.4517 13 13.0729V11H7Z" fill="currentColor"/></svg>)";
static const char* kFluentAnnotHighlightBrush =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M5.5 1.99902C5.22386 1.99902 5 2.22288 5 2.49902L5.00002 11.0034C5.00002 12.1079 5.89545 13.0034 7.00002 13.0034H8.00411V16.0007C8.00411 17.1053 8.89954 18.0007 10.0041 18.0007C11.1087 18.0007 12.0041 17.1053 12.0041 16.0007V13.0034H13C14.1046 13.0034 15 12.1079 15 11.0034V9.50339L15 9.49897V2.49902C15 2.22288 14.7761 1.99902 14.5 1.99902H5.5ZM6.00002 10.0034H14V11.0034C14 11.5557 13.5523 12.0034 13 12.0034H11.5041C11.228 12.0034 11.0041 12.2272 11.0041 12.5034V16.0007C11.0041 16.553 10.5564 17.0007 10.0041 17.0007C9.45183 17.0007 9.00411 16.553 9.00411 16.0007V12.5034C9.00411 12.2272 8.78026 12.0034 8.50411 12.0034H7.00002C6.44773 12.0034 6.00002 11.5557 6.00002 11.0034V10.0034ZM14 9.00339H6V2.99902H10V4.49902C10 4.77517 10.2239 4.99902 10.5 4.99902C10.7761 4.99902 11 4.77517 11 4.49902V2.99902H12V5.50122C12 5.77736 12.2239 6.00122 12.5 6.00122C12.7761 6.00122 13 5.77736 13 5.50122V2.99902H14V9.00339Z" fill="currentColor"/></svg>)";
static const char* kFluentAnnotInk =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M3.00202 2.95549C3.02662 2.68044 3.26952 2.47742 3.54456 2.50202L6.58669 2.7741C8.7402 2.97856 10.8009 3.22451 12.4911 3.50316C14.1559 3.77764 15.5318 4.09404 16.263 4.46343C16.4493 4.55752 16.6332 4.67387 16.77 4.8234C16.913 4.97966 17.0414 5.21801 16.9874 5.51034C16.9382 5.77655 16.7581 5.96233 16.5966 6.08401C16.4275 6.21138 16.2095 6.32116 15.9597 6.42023C14.9739 6.81123 13.0719 7.19381 10.0374 7.57377C7.89027 7.84262 6.59628 8.10489 5.93052 8.34149C5.92399 8.34381 5.91755 8.34612 5.91119 8.34842C5.99759 8.37891 6.09838 8.41093 6.21456 8.44391C6.55409 8.54027 6.98375 8.63364 7.48508 8.72179C8.48682 8.89794 9.74383 9.04795 11.0751 9.16198C12.0794 9.24799 13.1527 9.38416 14.0653 9.55688C14.5213 9.64318 14.9443 9.73992 15.3018 9.84632C15.6487 9.94953 15.9736 10.073 16.206 10.2272C16.3205 10.3031 16.4566 10.4148 16.5442 10.5756C16.6464 10.7629 16.6656 10.9893 16.5659 11.2034C16.4809 11.3857 16.3322 11.5097 16.2022 11.5938C16.0652 11.6825 15.8982 11.7593 15.7105 11.8285C14.9738 12.1002 13.6257 12.3589 11.4857 12.6035C9.3559 12.8469 8.04076 13.1584 7.297 13.4815C6.92322 13.6439 6.74155 13.7893 6.66297 13.8878C6.60336 13.9626 6.61073 13.9946 6.61887 14.0246C6.6362 14.0884 6.70117 14.205 6.87628 14.3655C7.04521 14.5204 7.2811 14.6838 7.5719 14.8483C8.15155 15.1762 8.89107 15.4762 9.59824 15.7078L12.2371 16.5221C12.5009 16.6035 12.6488 16.8834 12.5674 17.1473C12.486 17.4112 12.2061 17.5591 11.9422 17.4776L9.29117 16.6596C8.5459 16.4157 7.73769 16.091 7.07954 15.7186C6.75089 15.5327 6.44497 15.3267 6.20052 15.1026C5.96225 14.8842 5.74228 14.6122 5.65389 14.2868C5.55632 13.9278 5.63719 13.5703 5.88111 13.2644C6.10606 12.9823 6.45794 12.7558 6.89852 12.5643C7.78349 12.1798 9.22034 11.8559 11.3722 11.61C13.4652 11.3708 14.6962 11.1272 15.3219 10.9057C15.2348 10.8733 15.1333 10.8395 15.0166 10.8048C14.7028 10.7114 14.3155 10.622 13.8794 10.5394C13.0077 10.3745 11.9692 10.2422 10.9898 10.1583C9.64157 10.0428 8.35293 9.88972 7.31191 9.70667C6.79185 9.61523 6.32584 9.51498 5.94153 9.4059C5.57019 9.30051 5.22899 9.17456 4.99217 9.0137C4.87574 8.93462 4.7311 8.81191 4.65005 8.62902C4.55339 8.41089 4.57828 8.17872 4.69448 7.98712C4.79326 7.82423 4.94407 7.71111 5.08007 7.63056C5.22359 7.54555 5.39793 7.46951 5.59566 7.39924C6.37433 7.12251 7.76549 6.85045 9.91317 6.58153C12.9575 6.20033 14.7392 5.82855 15.591 5.49068C15.6971 5.44859 15.7818 5.40966 15.8484 5.3748C15.837 5.3687 15.8249 5.36243 15.8122 5.356C15.2384 5.06617 14.0127 4.76752 12.3284 4.48983C10.6697 4.21636 8.63435 3.97303 6.49354 3.76975L3.45548 3.49803C3.18044 3.47343 2.97742 3.23053 3.00202 2.95549Z" fill="currentColor"/></svg>)";
static const char* kFluentAnnotLine =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M2 9.5C2 9.22386 2.22386 9 2.5 9H17.5C17.7761 9 18 9.22386 18 9.5C18 9.77614 17.7761 10 17.5 10H2.5C2.22386 10 2 9.77614 2 9.5Z" fill="currentColor"/></svg>)";
static const char* kFluentAnnotPolyLine =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M15.5 4C14.6716 4 14 4.67157 14 5.5C14 6.32843 14.6716 7 15.5 7C16.3284 7 17 6.32843 17 5.5C17 4.67157 16.3284 4 15.5 4ZM13 5.5C13 4.11929 14.1193 3 15.5 3C16.8807 3 18 4.11929 18 5.5C18 6.88071 16.8807 8 15.5 8C15.1663 8 14.8479 7.93463 14.5569 7.81601L13.2748 9.73925C13.7231 10.1911 14 10.8132 14 11.5C14 12.8807 12.8807 14 11.5 14C10.6487 14 9.8968 13.5745 9.44534 12.9246L6.94887 13.9945C6.98239 14.1578 7 14.3268 7 14.5C7 15.8807 5.88071 17 4.5 17C3.11929 17 2 15.8807 2 14.5C2 13.1193 3.11929 12 4.5 12C5.35132 12 6.10325 12.4255 6.55471 13.0755L9.05115 12.0056C9.01761 11.8423 9 11.6732 9 11.5C9 10.1193 10.1193 9 11.5 9C11.8337 9 12.1521 9.06537 12.4431 9.18399L13.7252 7.26075C13.2769 6.8089 13 6.18679 13 5.5ZM10 11.5C10 12.3284 10.6716 13 11.5 13C12.3284 13 13 12.3284 13 11.5C13 10.6716 12.3284 10 11.5 10C10.6716 10 10 10.6716 10 11.5ZM3 14.5C3 15.3284 3.67157 16 4.5 16C5.32843 16 6 15.3284 6 14.5C6 13.6716 5.32843 13 4.5 13C3.67157 13 3 13.6716 3 14.5Z" fill="currentColor"/></svg>)";
static const char* kFluentAnnotPolygon =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M8.39185 1.64806C9.34873 0.780344 10.8091 0.78447 11.7611 1.65758L17.1918 6.63854C17.9205 7.30682 18.1868 8.34174 17.8713 9.27874L15.8448 15.2972C15.5023 16.3143 14.5488 16.9994 13.4755 16.9994H6.64918C5.59607 16.9994 4.65588 16.3395 4.29798 15.349L2.14889 9.40165C1.80437 8.44821 2.06974 7.38111 2.82072 6.7001L8.39185 1.64806ZM11.0851 2.39455C10.514 1.87068 9.63773 1.86821 9.0636 2.38884L3.49247 7.44088C3.04188 7.84948 2.88266 8.48974 3.08938 9.0618L5.23846 15.0092C5.4532 15.6034 6.01731 15.9994 6.64918 15.9994H13.4755C14.1195 15.9994 14.6916 15.5884 14.8971 14.9781L16.9236 8.95963C17.1129 8.39743 16.9531 7.77648 16.5159 7.37551L11.0851 2.39455Z" fill="currentColor"/></svg>)";
static const char* kFluentAnnotRedact =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M2 7C2 5.34315 3.34315 4 5 4H15C16.6569 4 18 5.34315 18 7V13C18 14.6569 16.6569 16 15 16H5C3.34315 16 2 14.6569 2 13V7ZM5 5C3.89543 5 3 5.89543 3 7V13C3 14.1046 3.89543 15 5 15H15C16.1046 15 17 14.1046 17 13V7C17 5.89543 16.1046 5 15 5H5Z" fill="currentColor"/><rect x="6" y="8" width="8" height="4" rx="1" fill="currentColor"/></svg>)";
static const char* kFluentAnnotSquare =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M3 6C3 4.34315 4.34315 3 6 3H14C15.6569 3 17 4.34315 17 6V14C17 15.6569 15.6569 17 14 17H6C4.34315 17 3 15.6569 3 14V6ZM6 4C4.89543 4 4 4.89543 4 6V14C4 15.1046 4.89543 16 6 16H14C15.1046 16 16 15.1046 16 14V6C16 4.89543 15.1046 4 14 4H6Z" fill="currentColor"/></svg>)";
static const char* kFluentAnnotSquiggly =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M6 3.5C6 3.22386 5.77614 3 5.5 3C5.22386 3 5 3.22386 5 3.5V9.95455C5 12.7363 7.23385 15 10 15C12.7661 15 15 12.7363 15 9.95455V3.5C15 3.22386 14.7761 3 14.5 3C14.2239 3 14 3.22386 14 3.5V9.95455C14 12.1935 12.2044 14 10 14C7.79559 14 6 12.1935 6 9.95455V3.5Z" fill="currentColor"/><path d="M5 16.5q1.25 -1.5 2.5 0t2.5 0t2.5 0t2.5 0" stroke="currentColor" stroke-width="1" stroke-linecap="round"/></svg>)";
static const char* kFluentAnnotStamp =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg" stroke="currentColor" stroke-width="1" stroke-linecap="round" stroke-linejoin="round"><circle cx="10" cy="5" r="2.5"/><path d="M8.5 7v3.5M11.5 7v3.5"/><rect x="3.5" y="10.5" width="13" height="3.5" rx="1"/><path d="M5 16.5h10"/></svg>)";
static const char* kFluentAnnotStrikeOut =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M6.52795 4.0264C7.42823 3.40313 8.65353 3 10.0001 3C12.6884 3 14.3259 4.43446 14.9001 5.2C15.0657 5.42091 15.021 5.73431 14.8001 5.9C14.5791 6.06569 14.2657 6.02091 14.1001 5.8C13.6742 5.23221 12.3117 4 10.0001 4C8.84657 4 7.82188 4.34687 7.09716 4.8486C6.35928 5.35944 6.00005 5.9758 6.00005 6.5C6.00005 7.40887 6.43221 7.98368 7.16703 8.43273C7.5285 8.65363 7.95091 8.83593 8.4155 9H6.23017C5.49804 8.43014 5.00005 7.63702 5.00005 6.5C5.00005 5.5242 5.64083 4.64056 6.52795 4.0264ZM16.5 10C16.7761 10 17 10.2239 17 10.5C17 10.7761 16.7761 11 16.5 11H13.7699C14.5021 11.5699 15.0001 12.363 15.0001 13.5C15.0001 14.7277 14.2789 15.6202 13.3235 16.1812C12.3776 16.7366 11.1598 17 10.0001 17C8.87386 17 7.92209 16.8723 7.10718 16.5218C6.27999 16.166 5.63015 15.5965 5.08403 14.7774C4.93085 14.5476 4.99294 14.2372 5.2227 14.084C5.45247 13.9308 5.7629 13.9929 5.91608 14.2226C6.36995 14.9035 6.87636 15.334 7.5023 15.6032C8.14051 15.8777 8.93875 16 10.0001 16C11.0278 16 12.0601 15.7634 12.8172 15.3188C13.5649 14.8798 14.0001 14.2723 14.0001 13.5C14.0001 12.5911 13.5679 12.0163 12.8331 11.5673C12.4716 11.3464 12.0492 11.1641 11.5846 11H3.5C3.22386 11 3 10.7761 3 10.5C3 10.2239 3.22386 10 3.5 10H16.5Z" fill="currentColor"/></svg>)";
static const char* kFluentAnnotText =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M14 3C15.5977 3 16.9037 4.24892 16.9949 5.82373L17 6V10.3787C17 10.8502 16.8335 11.3045 16.5331 11.6631L16.4142 11.7929L11.7929 16.4142C11.4595 16.7476 11.0205 16.9511 10.5545 16.9923L10.3787 17H6C4.40232 17 3.09634 15.7511 3.00509 14.1763L3 14V6C3 4.40232 4.24892 3.09634 5.82373 3.00509L6 3H14ZM14 4H6C4.94564 4 4.08183 4.81588 4.00549 5.85074L4 6V14C4 15.0544 4.81588 15.9182 5.85074 15.9945L6 16H10V13C10 11.4023 11.2489 10.0963 12.8237 10.0051L13 10H16V6C16 4.94564 15.1841 4.08183 14.1493 4.00549L14 4ZM15.7825 11.0013L13 11C11.9456 11 11.0818 11.8159 11.0055 12.8507L11 13V15.781L11.0858 15.7071L15.7071 11.0858C15.7339 11.059 15.7591 11.0307 15.7825 11.0013Z" fill="currentColor"/></svg>)";
static const char* kFluentAnnotUnderline =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M6 3.5C6 3.22386 5.77614 3 5.5 3C5.22386 3 5 3.22386 5 3.5V9.95455C5 12.7363 7.23385 15 10 15C12.7661 15 15 12.7363 15 9.95455V3.5C15 3.22386 14.7761 3 14.5 3C14.2239 3 14 3.22386 14 3.5V9.95455C14 12.1935 12.2044 14 10 14C7.79559 14 6 12.1935 6 9.95455V3.5ZM5 16.5C5 16.2239 5.22386 16 5.5 16H14.5C14.7761 16 15 16.2239 15 16.5C15 16.7761 14.7761 17 14.5 17H5.5C5.22386 17 5 16.7761 5 16.5Z" fill="currentColor"/></svg>)";
static const char* kFluentApplyRedactions =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M6 2C4.89543 2 4 2.89543 4 4V9.20703C4.32228 9.11588 4.65659 9.05337 5 9.02242V4C5 3.44772 5.44772 3 6 3H10V6.5C10 7.32843 10.6716 8 11.5 8H15V16C15 16.5523 14.5523 17 14 17H10.4003C10.2174 17.3578 9.99647 17.6929 9.74284 18H14C15.1046 18 16 17.1046 16 16V7.41421C16 7.01639 15.842 6.63486 15.5607 6.35355L11.6464 2.43934C11.3651 2.15804 10.9836 2 10.5858 2H6ZM14.7929 7H11.5C11.2239 7 11 6.77614 11 6.5V3.20711L14.7929 7ZM10 14.5C10 16.9853 7.98528 19 5.5 19C3.01472 19 1 16.9853 1 14.5C1 12.0147 3.01472 10 5.5 10C7.98528 10 10 12.0147 10 14.5ZM7.85355 12.6464C7.65829 12.4512 7.34171 12.4512 7.14645 12.6464L4.5 15.2929L3.85355 14.6464C3.65829 14.4512 3.34171 14.4512 3.14645 14.6464C2.95118 14.8417 2.95118 15.1583 3.14645 15.3536L4.14645 16.3536C4.34171 16.5488 4.65829 16.5488 4.85355 16.3536L7.85355 13.3536C8.04882 13.1583 8.04882 12.8417 7.85355 12.6464Z" fill="currentColor"/></svg>)";
static const char* kFluentArrowUp =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M3.13269 9.16094C2.94651 9.36488 2.96091 9.68113 3.16485 9.86731C3.36879 10.0535 3.68504 10.0391 3.87122 9.83515L9.50195 3.6673L9.50195 17.498C9.50195 17.7742 9.72581 17.998 10.002 17.998C10.2781 17.998 10.502 17.7742 10.502 17.498L10.502 3.67019L16.13 9.83515C16.3162 10.0391 16.6325 10.0535 16.8364 9.86731C17.0404 9.68113 17.0548 9.36488 16.8686 9.16094L10.5545 2.24458C10.4268 2.10464 10.2592 2.02481 10.0861 2.0051C10.0587 2.00046 10.0306 1.99805 10.002 1.99805C9.97508 1.99805 9.9487 2.00017 9.92298 2.00425C9.74708 2.02242 9.57641 2.10253 9.44673 2.24458L3.13269 9.16094Z" fill="currentColor"/></svg>)";
static const char* kFluentArrowsDiagonal =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M15.5 4C15.7761 4 16 4.22386 16 4.5V10.5C16 10.7761 15.7761 11 15.5 11C15.2239 11 15 10.7761 15 10.5V5.70703L5.70703 15H10.5C10.7761 15 11 15.2239 11 15.5C11 15.7761 10.7761 16 10.5 16H4.5C4.22386 16 4 15.7761 4 15.5V9.5C4 9.22386 4.22386 9 4.5 9C4.77614 9 5 9.22386 5 9.5V14.293L14.293 5H9.5C9.22386 5 9 4.77614 9 4.5C9 4.22386 9.22386 4 9.5 4H15.5Z" fill="currentColor"/></svg>)";
static const char* kFluentArrowsDiagonalMinimize =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M8.50001 11C8.77613 11 9.00001 11.2239 9.00001 11.5V16.5C8.99997 16.7761 8.77611 17 8.50001 17C8.22391 17 8.00005 16.7761 8.00001 16.5V12.707L2.85352 17.8535C2.65827 18.0487 2.34174 18.0487 2.14649 17.8535C1.95124 17.6583 1.95126 17.3418 2.14649 17.1465L7.29298 12H3.50001C3.22391 12 3.00005 11.7761 3.00001 11.5C3.00001 11.2239 3.22388 11 3.50001 11H8.50001ZM17.1465 2.14649C17.3418 1.95123 17.6583 1.95123 17.8535 2.14649C18.0488 2.34176 18.0488 2.65828 17.8535 2.85352L12.707 8.00001H16.5C16.7761 8.00003 17 8.22388 17 8.50001C17 8.77611 16.7761 9 16.5 9.00001H11.5C11.2239 8.99999 11.0001 8.77611 11 8.50001V3.50001C11 3.22388 11.2239 3.00003 11.5 3.00001C11.7761 3.00003 12 3.22388 12 3.50001V7.29298L17.1465 2.14649Z" fill="currentColor"/></svg>)";
static const char* kFluentCurrentLocation =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M10 13C11.6569 13 13 11.6569 13 10C13 8.34315 11.6569 7 10 7C8.34315 7 7 8.34315 7 10C7 11.6569 8.34315 13 10 13ZM10.5 2.5C10.5 2.22386 10.2761 2 10 2C9.72386 2 9.5 2.22386 9.5 2.5V4.02054C6.5851 4.26101 4.26101 6.5851 4.02054 9.5H2.5C2.22386 9.5 2 9.72386 2 10C2 10.2761 2.22386 10.5 2.5 10.5H4.02054C4.26101 13.4149 6.5851 15.739 9.5 15.9795V17.5C9.5 17.7761 9.72386 18 10 18C10.2761 18 10.5 17.7761 10.5 17.5V15.9795C13.4149 15.739 15.739 13.4149 15.9795 10.5H17.5C17.7761 10.5 18 10.2761 18 10C18 9.72386 17.7761 9.5 17.5 9.5H15.9795C15.739 6.5851 13.4149 4.26101 10.5 4.02054V2.5ZM10 15C7.23858 15 5 12.7614 5 10C5 7.23858 7.23858 5 10 5C12.7614 5 15 7.23858 15 10C15 12.7614 12.7614 15 10 15Z" fill="currentColor"/></svg>)";
static const char* kFluentFindAnnotation =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M4 4C4 2.89543 4.89543 2 6 2H10.5858C10.9836 2 11.3651 2.15804 11.6464 2.43934L15.5607 6.35355C15.842 6.63486 16 7.01639 16 7.41421V16C16 17.1046 15.1046 18 14 18H11.9146C11.8424 17.7953 11.7244 17.6031 11.5607 17.4393L11.1213 17H14C14.5523 17 15 16.5523 15 16V8H11.5C10.6716 8 10 7.32843 10 6.5V3H6C5.44772 3 5 3.44772 5 4V9.02746C4.65327 9.06579 4.31841 9.14352 4 9.25606V4ZM11.5 7H14.7929L11 3.20711V6.5C11 6.77614 11.2239 7 11.5 7ZM5.5 17C6.2862 17 7.01185 16.7408 7.59615 16.3031L10.1464 18.8535C10.3417 19.0488 10.6583 19.0488 10.8535 18.8535C11.0488 18.6583 11.0488 18.3417 10.8536 18.1464L8.30324 15.596C8.74082 15.0117 9 14.2861 9 13.5C9 11.567 7.433 10 5.5 10C3.567 10 2 11.567 2 13.5C2 15.433 3.567 17 5.5 17ZM5.5 16C4.11929 16 3 14.8807 3 13.5C3 12.1193 4.11929 11 5.5 11C6.88071 11 8 12.1193 8 13.5C8 14.8807 6.88071 16 5.5 16Z" fill="currentColor"/></svg>)";
static const char* kFluentInkEraser =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M11.197 2.43934C11.7828 1.85355 12.7326 1.85355 13.3184 2.43934L17.561 6.68198C18.1468 7.26777 18.1468 8.21751 17.561 8.8033L9.36408 17.0002H14.5001C14.7763 17.0002 15.0001 17.2241 15.0001 17.5002C15.0001 17.7764 14.7763 18.0002 14.5001 18.0002H7.81974C7.40996 18.0217 6.99303 17.876 6.68003 17.5629L2.43739 13.3203C1.8516 12.7345 1.8516 11.7848 2.43739 11.199L11.197 2.43934ZM12.6112 3.14645C12.416 2.95118 12.0994 2.95118 11.9041 3.14645L5.53846 9.51212L10.4882 14.4619L16.8539 8.09619C17.0491 7.90093 17.0491 7.58435 16.8539 7.38909L12.6112 3.14645ZM9.7811 15.169L4.83135 10.2192L3.14449 11.9061C2.94923 12.1014 2.94923 12.4179 3.14449 12.6132L7.38713 16.8558C7.5824 17.0511 7.89898 17.0511 8.09424 16.8558L9.7811 15.169Z" fill="currentColor"/></svg>)";
static const char* kFluentListDetails =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M3 5.5C3.55228 5.5 4 5.05228 4 4.5C4 3.94772 3.55228 3.5 3 3.5C2.44772 3.5 2 3.94772 2 4.5C2 5.05228 2.44772 5.5 3 5.5ZM6 4.5C6 4.22386 6.22386 4 6.5 4H17.5C17.7761 4 18 4.22386 18 4.5C18 4.77614 17.7761 5 17.5 5H6.5C6.22386 5 6 4.77614 6 4.5ZM6 9.5C6 9.22386 6.22386 9 6.5 9H17.5C17.7761 9 18 9.22386 18 9.5C18 9.77614 17.7761 10 17.5 10H6.5C6.22386 10 6 9.77614 6 9.5ZM6.5 14C6.22386 14 6 14.2239 6 14.5C6 14.7761 6.22386 15 6.5 15H17.5C17.7761 15 18 14.7761 18 14.5C18 14.2239 17.7761 14 17.5 14H6.5ZM4 14.5C4 15.0523 3.55228 15.5 3 15.5C2.44772 15.5 2 15.0523 2 14.5C2 13.9477 2.44772 13.5 3 13.5C3.55228 13.5 4 13.9477 4 14.5ZM3 10.5C3.55228 10.5 4 10.0523 4 9.5C4 8.94772 3.55228 8.5 3 8.5C2.44772 8.5 2 8.94772 2 9.5C2 10.0523 2.44772 10.5 3 10.5Z" fill="currentColor"/></svg>)";
static const char* kFluentMatchCase =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M12.5 3.5C12.7761 3.5 13 3.72386 13 4V8.89121C13.5308 8.337 14.2316 8 15 8C16.6569 8 18 9.567 18 11.5C18 13.433 16.6569 15 15 15C14.2316 15 13.5308 14.663 13 14.1088V14.5C13 14.7761 12.7761 15 12.5 15C12.2239 15 12 14.7761 12 14.5V4C12 3.72386 12.2239 3.5 12.5 3.5ZM15 14C15.9655 14 17 13.0309 17 11.5C17 9.96911 15.9655 9 15 9C14.0345 9 13 9.96911 13 11.5C13 13.0309 14.0345 14 15 14ZM6.95657 3.83574C6.8875 3.63714 6.70155 3.50299 6.49131 3.50005C6.28106 3.49711 6.09144 3.62603 6.01685 3.82262L3.29341 11H3.27297V11.0539L2.03266 14.3226C1.93469 14.5808 2.06457 14.8695 2.32275 14.9675C2.58093 15.0654 2.86965 14.9356 2.96761 14.6774L3.98354 12L8.73755 12L9.66425 14.6643C9.75497 14.9251 10.0399 15.063 10.3008 14.9722C10.5616 14.8815 10.6995 14.5966 10.6087 14.3357L6.95657 3.83574ZM4.36298 11L6.46389 5.46323L8.38973 11L4.36298 11Z" fill="currentColor"/></svg>)";
static const char* kFluentMatchWholeWord =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M11.5 15C11.6326 15 11.7598 14.9473 11.8536 14.8536C11.9473 14.7598 12 14.6326 12 14.5V14.109C12.2551 14.3859 12.5641 14.6077 12.908 14.7609C13.252 14.9141 13.6235 14.9955 14 15C14.86 14.9287 15.6572 14.5213 16.2188 13.8661C16.7804 13.2109 17.0611 12.3608 17 11.5C17.0611 10.6392 16.7804 9.78905 16.2188 9.13386C15.6572 8.47866 14.86 8.07126 14 8C13.6235 8.00453 13.252 8.08589 12.908 8.2391C12.5641 8.39231 12.2551 8.61414 12 8.891V4C12 3.86739 11.9473 3.74021 11.8536 3.64645C11.7598 3.55268 11.6326 3.5 11.5 3.5C11.3674 3.5 11.2402 3.55268 11.1464 3.64645C11.0527 3.74021 11 3.86739 11 4V14.5C11 14.6326 11.0527 14.7598 11.1464 14.8536C11.2402 14.9473 11.3674 15 11.5 15ZM14 9C14.5939 9.07282 15.1357 9.3752 15.5095 9.84242C15.8832 10.3096 16.0593 10.9046 16 11.5C16.0593 12.0954 15.8832 12.6904 15.5095 13.1576C15.1357 13.6248 14.5939 13.9272 14 14C13.4061 13.9272 12.8643 13.6248 12.4905 13.1576C12.1168 12.6904 11.9407 12.0954 12 11.5C11.9407 10.9046 12.1168 10.3096 12.4905 9.84242C12.8643 9.3752 13.4061 9.07282 14 9V9ZM4.871 14.884C5.41876 14.9954 5.98459 14.9817 6.52634 14.8441C7.0681 14.7064 7.57182 14.4483 8 14.089V14.5C8 14.6326 8.05268 14.7598 8.14645 14.8536C8.24021 14.9473 8.36739 15 8.5 15C8.63261 15 8.75979 14.9473 8.85355 14.8536C8.94732 14.7598 9 14.6326 9 14.5V10.462C9.05051 9.97915 8.95614 9.49219 8.72889 9.06316C8.50165 8.63414 8.15183 8.28249 7.724 8.053C7.14128 7.77817 6.49931 7.65273 5.856 7.688C5.31 7.70105 4.7724 7.82524 4.276 8.053C4.15745 8.11241 4.06736 8.21648 4.02554 8.34232C3.98372 8.46815 3.9936 8.60545 4.053 8.724C4.11241 8.84255 4.21648 8.93264 4.34232 8.97446C4.46815 9.01628 4.60545 9.0064 4.724 8.947C5.09296 8.7838 5.49064 8.69543 5.894 8.687C6.36902 8.65897 6.84364 8.74826 7.276 8.947C7.51352 9.07043 7.70909 9.26154 7.83797 9.49615C7.96684 9.73077 8.02323 9.99833 8 10.265C7.54548 10.1242 7.07519 10.0406 6.6 10.016C5.76806 9.94784 4.93608 10.1468 4.225 10.584C3.82951 10.8263 3.51414 11.1797 3.31826 11.6001C3.12239 12.0205 3.05467 12.4893 3.12358 12.948C3.19248 13.4067 3.39495 13.8349 3.70572 14.1792C4.01648 14.5235 4.42177 14.7686 4.871 14.884V14.884ZM4.777 11.417C5.30955 11.1 5.92887 10.96 6.546 11.017C7.04389 11.0422 7.53464 11.1462 8 11.325V12.789C7.65336 13.2014 7.20918 13.5207 6.7078 13.7179C6.20641 13.9151 5.66372 13.9838 5.129 13.918C4.86531 13.8528 4.62715 13.7102 4.44518 13.5086C4.2632 13.3069 4.14572 13.0554 4.10787 12.7864C4.07001 12.5175 4.1135 12.2433 4.23275 11.9993C4.352 11.7552 4.54154 11.5524 4.777 11.417V11.417ZM19 16V16.5C19 16.8978 18.842 17.2794 18.5607 17.5607C18.2794 17.842 17.8978 18 17.5 18H2.5C2.10218 18 1.72064 17.842 1.43934 17.5607C1.15803 17.2794 1 16.8978 1 16.5V16C1 15.8674 1.05268 15.7402 1.14645 15.6464C1.24021 15.5527 1.36739 15.5 1.5 15.5C1.63261 15.5 1.75979 15.5527 1.85355 15.6464C1.94732 15.7402 2 15.8674 2 16V16.5C2 16.6326 2.05268 16.7598 2.14645 16.8536C2.24021 16.9473 2.36739 17 2.5 17H17.5C17.6326 17 17.7598 16.9473 17.8536 16.8536C17.9473 16.7598 18 16.6326 18 16.5V16C18 15.8674 18.0527 15.7402 18.1464 15.6464C18.2402 15.5527 18.3674 15.5 18.5 15.5C18.6326 15.5 18.7598 15.5527 18.8536 15.6464C18.9473 15.7402 19 15.8674 19 16Z" fill="currentColor"/></svg>)";
static const char* kFluentSigInvalid =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M10 2C14.4183 2 18 5.58172 18 10C18 14.4183 14.4183 18 10 18C5.58172 18 2 14.4183 2 10C2 5.58172 5.58172 2 10 2ZM10 3C6.13401 3 3 6.13401 3 10C3 13.866 6.13401 17 10 17C13.866 17 17 13.866 17 10C17 6.13401 13.866 3 10 3ZM7.80943 7.11372L7.87868 7.17157L10 9.29289L12.1213 7.17157C12.2949 6.99801 12.5643 6.97872 12.7592 7.11372L12.8284 7.17157C13.002 7.34514 13.0213 7.61456 12.8863 7.80943L12.8284 7.87868L10.7071 10L12.8284 12.1213C13.002 12.2949 13.0213 12.5643 12.8863 12.7592L12.8284 12.8284C12.6549 13.002 12.3854 13.0213 12.1906 12.8863L12.1213 12.8284L10 10.7071L7.87868 12.8284C7.70511 13.002 7.43569 13.0213 7.24082 12.8863L7.17157 12.8284C6.99801 12.6549 6.97872 12.3854 7.11372 12.1906L7.17157 12.1213L9.29289 10L7.17157 7.87868C6.99801 7.70511 6.97872 7.43569 7.11372 7.24082L7.17157 7.17157C7.34514 6.99801 7.61456 6.97872 7.80943 7.11372Z" fill="currentColor"/></svg>)";
static const char* kFluentSigProblem =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M7.37013 3.55566C8.50949 1.48158 11.4895 1.48168 12.629 3.55566L18.1251 13.5605C19.2227 15.5597 17.7759 18.0046 15.4952 18.0049H4.5039C2.22288 18.0048 0.776902 15.5598 1.87498 13.5605L7.37013 3.55566ZM11.753 4.03711C10.9934 2.65441 9.00677 2.65456 8.24709 4.03711L2.75096 14.042C2.01908 15.3748 2.98329 17.0048 4.5039 17.0049H15.4952C17.0156 17.0046 17.9798 15.3747 17.2481 14.042L11.753 4.03711ZM10 12.75C10.4142 12.7501 10.75 13.0858 10.75 13.5C10.75 13.9141 10.4141 14.2499 10 14.25C9.58587 14.25 9.2501 13.9141 9.25003 13.5C9.25003 13.0858 9.58582 12.75 10 12.75ZM10 6.5C10.2761 6.50007 10.5 6.7239 10.5 7V11C10.5 11.276 10.2761 11.4999 10 11.5C9.72394 11.5 9.50011 11.2761 9.50003 11V7C9.50003 6.72386 9.72389 6.5 10 6.5Z" fill="currentColor"/></svg>)";
static const char* kFluentSigValid =
    R"(<svg width="20" height="20" viewBox="0 0 20 20" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M10 2C14.4183 2 18 5.58172 18 10C18 14.4183 14.4183 18 10 18C5.58172 18 2 14.4183 2 10C2 5.58172 5.58172 2 10 2ZM10 3C6.13401 3 3 6.13401 3 10C3 13.866 6.13401 17 10 17C13.866 17 17 13.866 17 10C17 6.13401 13.866 3 10 3ZM13.3584 7.64645C13.532 7.82001 13.5513 8.08944 13.4163 8.28431L13.3584 8.35355L9.35355 12.3584C9.17999 12.532 8.91056 12.5513 8.71569 12.4163L8.64645 12.3584L6.64645 10.3584C6.45118 10.1632 6.45118 9.84658 6.64645 9.65131C6.82001 9.47775 7.08944 9.45846 7.28431 9.59346L7.35355 9.65131L9 11.298L12.6513 7.64645C12.8466 7.45118 13.1632 7.45118 13.3584 7.64645Z" fill="currentColor"/></svg>)";

// the Fluent version of a built-in icon when a Windows 11 theme is current;
// `svg` itself otherwise (custom icons from settings, icons without one)
static Str MaybeFluentIcon(Str svg) {
    if (!ThemeIsWin11()) {
        return svg;
    }
    static const struct {
        const char** tabler;
        const char* fluent;
    } kFluentIcons[] = {
        {&gIconAnnotCaret, kFluentAnnotCaret},
        {&gIconAnnotCircle, kFluentAnnotCircle},
        {&gIconAnnotComment, kFluentAnnotComment},
        {&gIconAnnotFileAttachment, kFluentAnnotFileAttachment},
        {&gIconAnnotFreeText, kFluentAnnotFreeText},
        {&gIconAnnotHighlight, kFluentAnnotHighlight},
        {&gIconAnnotHighlightBrush, kFluentAnnotHighlightBrush},
        {&gIconAnnotInk, kFluentAnnotInk},
        {&gIconAnnotLine, kFluentAnnotLine},
        {&gIconAnnotPolyLine, kFluentAnnotPolyLine},
        {&gIconAnnotPolygon, kFluentAnnotPolygon},
        {&gIconAnnotRedact, kFluentAnnotRedact},
        {&gIconAnnotSquare, kFluentAnnotSquare},
        {&gIconAnnotSquiggly, kFluentAnnotSquiggly},
        {&gIconAnnotStamp, kFluentAnnotStamp},
        {&gIconAnnotStrikeOut, kFluentAnnotStrikeOut},
        {&gIconAnnotText, kFluentAnnotText},
        {&gIconAnnotUnderline, kFluentAnnotUnderline},
        {&gIconApplyRedactions, kFluentApplyRedactions},
        {&gIconArrowUp, kFluentArrowUp},
        {&gIconArrowsDiagonal, kFluentArrowsDiagonal},
        {&gIconArrowsDiagonalMinimize, kFluentArrowsDiagonalMinimize},
        {&gIconCurrentLocation, kFluentCurrentLocation},
        {&gIconDocument, kFluentLayoutSinglePage},
        {&gIconFindAnnotation, kFluentFindAnnotation},
        {&gIconInkEraser, kFluentInkEraser},
        {&gIconListDetails, kFluentListDetails},
        {&gIconMatchCase, kFluentMatchCase},
        {&gIconMatchWholeWord, kFluentMatchWholeWord},
        {&gIconNavigateBack, kFluentPagePrev},
        {&gIconNavigateForward, kFluentPageNext},
        {&gIconSigInvalid, kFluentSigInvalid},
        {&gIconSigProblem, kFluentSigProblem},
        {&gIconSigValid, kFluentSigValid},
        {&gIconAIChat, kFluentAIChat},
        {&gIconChapterNext, kFluentChapterNext},
        {&gIconChapterPrev, kFluentChapterPrev},
        {&gIconChevronDown, kFluentChevronDown},
        {&gIconChevronUp, kFluentChevronUp},
        {&gIconClose, kFluentClose},
        {&gIconCopy, kFluentCopy},
        {&gIconEditAnnotations, kFluentEditAnnotations},
        {&gIconEye, kFluentEye},
        {&gIconFileOpen, kFluentFileOpen},
        {&gIconHelpCircle, kFluentHelpCircle},
        {&gIconHome, kFluentHome},
        {&gIconHomeList, kFluentHomeList},
        {&gIconHomeThumbnails, kFluentHomeThumbnails},
        {&gIconLayoutContinuous, kFluentLayoutContinuous},
        {&gIconLayoutSinglePage, kFluentLayoutSinglePage},
        {&gIconOcr, kFluentOcr},
        {&gIconPageNext, kFluentPageNext},
        {&gIconPagePrev, kFluentPagePrev},
        {&gIconPauseSpeaking, kFluentPauseSpeaking},
        {&gIconPin, kFluentPin},
        {&gIconPrint, kFluentPrint},
        {&gIconRedo, kFluentRedo},
        {&gIconRotateLeft, kFluentRotateLeft},
        {&gIconRotateRight, kFluentRotateRight},
        {&gIconSave, kFluentSave},
        {&gIconSaveToNewFile, kFluentSaveToNewFile},
        {&gIconSearch, kFluentSearch},
        {&gIconSidebar, kFluentSidebar},
        {&gIconSidebarBookmarks, kFluentSidebarBookmarks},
        {&gIconSidebarFavorites, kFluentSidebarFavorites},
        {&gIconSidebarLayers, kFluentSidebarLayers},
        {&gIconSidebarSignatures, kFluentSidebarSignatures},
        {&gIconSpeak, kFluentSpeak},
        {&gIconTranslate, kFluentTranslate},
        {&gIconTrash, kFluentTrash},
        {&gIconUndo, kFluentUndo},
        {&gIconZoomIn, kFluentZoomIn},
        {&gIconZoomOut, kFluentZoomOut},
    };
    for (auto& it : kFluentIcons) {
        if (svg.s == *it.tabler) {
            return Str(it.fluent);
        }
    }
    return svg;
}

// A custom ToolbarSvgIcon comes from the settings file, so it can be malformed:
// a typo, or the file caught half-written by the settings watcher while the user
// is editing it. mupdf signals that by throwing, and an uncaught mupdf exception
// aborts the whole process, so everything here has to be inside fz_try.
static fz_pixmap* RenderSvgToFzPixmap(fz_context* ctx, Str svgData, int dx, int dy, Color fgCol, Color accentCol) {
    TempStr strokeCol = SerializeColorTemp(fgCol);
    TempStr svg = str::ReplaceTemp(svgData, StrL("currentColor"), strokeCol);
    if (str::Contains(svg, StrL("accentColor"))) {
        TempStr accentStr = SerializeColorTemp(accentCol);
        svg = str::ReplaceTemp(svg, StrL("accentColor"), accentStr);
    }

    fz_buffer* buf = nullptr;
    fz_display_list* list = nullptr;
    fz_device* dev = nullptr;
    fz_pixmap* pixmap = nullptr;
    fz_var(buf);
    fz_var(list);
    fz_var(dev);
    fz_var(pixmap);
    fz_try(ctx) {
        buf = fz_new_buffer_from_copied_data(ctx, (u8*)svg.s, svg.len);
        float svgWidth = 0;
        float svgHeight = 0;
        list = fz_new_display_list_from_svg(ctx, buf, nullptr, nullptr, &svgWidth, &svgHeight);
        if (svgWidth <= 0.f || svgHeight <= 0.f) {
            fz_throw(ctx, FZ_ERROR_GENERIC, "empty svg");
        }
        pixmap = fz_new_pixmap_with_bbox(ctx, fz_device_rgb(ctx), fz_make_irect(0, 0, dx, dy), nullptr, 1);
        fz_clear_pixmap(ctx, pixmap);
        dev = fz_new_draw_device(ctx, fz_scale((float)dx / svgWidth, (float)dy / svgHeight), pixmap);
        fz_run_display_list(ctx, list, dev, fz_identity, fz_infinite_rect, nullptr);
        fz_close_device(ctx, dev);
        fz_drop_device(ctx, dev);
        dev = nullptr;
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_display_list(ctx, list);
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        fz_drop_pixmap(ctx, pixmap);
        fz_report_error(ctx);
        logf("GetCachedPixmapForSvg: rendering svg icon failed with: '%s'\n", Str(fz_caught_message(ctx)));
        return nullptr;
    }
    return pixmap;
}

static void BlitFzPixmapBgra(u8* dstSamples, ptrdiff_t dstStride, fz_pixmap* src) {
    int dx = src->w;
    int dy = src->h;
    int srcN = src->n;
    int srcAlpha = src->alpha;
    auto srcStride = src->stride;
    for (size_t y = 0; y < (size_t)dy; y++) {
        u8* s = src->samples + (srcStride * y);
        u8* d = dstSamples + (dstStride * y);
        for (int x = 0; x < dx; x++) {
            d[0] = s[2];
            d[1] = s[1];
            d[2] = s[0];
            d[3] = srcAlpha ? s[srcN - 1] : 0xff;
            d += 4;
            s += srcN;
        }
    }
}

// BGRA DIB, alpha-premultiplied, transparent where the SVG left the background.
static Pixmap* RenderSvgToPixmap(Str svgData, int dx, int dy, Color fgCol, Color accentCol) {
    Pixmap* px = AllocPixmapDIB(dx, dy);
    if (!px) {
        return nullptr;
    }
    memset(px->data, 0, (size_t)px->stride * (size_t)dy);
    px->premultiplied = true;

    // an icon with a <text> needs a base14 font, which mupdf only gets from the
    // embedded archive; without the loader the render throws and the icon comes
    // out blank (#6186). EngineMupdf installs it too, but not until a document
    // is opened, long after the toolbar renders its icons.
    static fz_context* ctx = nullptr;
    if (!ctx) {
        InstallEmbeddedFontLoader();
        ctx = fz_new_context_windows();
    }
    fz_pixmap* pixmap = RenderSvgToFzPixmap(ctx, svgData, dx, dy, fgCol, accentCol);
    if (pixmap) {
        BlitFzPixmapBgra(px->data, px->stride, pixmap);
        u8* row = px->data;
        for (int y = 0; y < dy; y++) {
            u8* d = row;
            for (int x = 0; x < dx; x++) {
                if (d[3] == 0) {
                    d[0] = d[1] = d[2] = 0;
                }
                d += 4;
            }
            row += px->stride;
        }
        fz_drop_pixmap(ctx, pixmap);
    }
    return px;
}

// Super-set of the old GetPixmapForIcon / SelToolbarIcon caches: keyed by
// SVG bytes (built-in gIcon* or a user-provided string), size, and colors.
struct SvgPixmapCacheEntry {
    SvgPixmapCacheEntry* next = nullptr;
    Str svg; // owned
    int dx = 0;
    int dy = 0;
    Color fg = 0;
    Color accent = 0;
    Pixmap* pixmap = nullptr; // owned

    ~SvgPixmapCacheEntry() {
        str::Free(svg);
        FreePixmap(pixmap);
    }
};

static SvgPixmapCacheEntry* gSvgPixmapCache = nullptr;

// Render `svg` at dx×dy in fg (theme text color if unset; bg is unused).
// The Pixmap belongs to the cache and stays valid until the app exits.
Pixmap* GetCachedPixmapForSvg(Str svg, int dx, int dy, Color fg, Color bg) {
    (void)bg;
    if (str::IsEmptyOrWhiteSpace(svg) || dx <= 0 || dy <= 0) {
        return nullptr;
    }
    svg = MaybeFluentIcon(svg);
    if (fg == kColorUnset) {
        fg = ThemeWindowTextColor();
    }
    // Explorer-style duotone Fluent icons: secondary accent detail takes the
    // live Windows accent color when enabled on a normal surface; disabled or
    // custom-tinted icons stay monochrome.
    bool isNormalFg = (fg == ThemeWindowTextColor() || fg == ThemeWindowDarkerTextColor());
    Color accent = (ThemeIsWin11() && isNormalFg) ? ThemeHotEdgeColor() : fg;
    for (SvgPixmapCacheEntry* e = gSvgPixmapCache; e; e = e->next) {
        if (e->dx == dx && e->dy == dy && e->fg == fg && e->accent == accent && str::Eq(e->svg, svg)) {
            return e->pixmap;
        }
    }
    Pixmap* px = RenderSvgToPixmap(svg, dx, dy, fg, accent);
    if (!px) {
        return nullptr;
    }
    auto* e = new SvgPixmapCacheEntry();
    e->svg = str::Dup(svg);
    e->dx = dx;
    e->dy = dy;
    e->fg = fg;
    e->accent = accent;
    e->pixmap = px;
    ListInsertFront(&gSvgPixmapCache, e);
    return px;
}

// Shutdown only. Toolbars, the home page and other VirtCtrls keep non-owning
// pointers to these pixmaps, so freeing entries while the app runs leaves them
// dangling until whatever re-binds them runs, and the next paint reads freed
// memory (crash 2026-09-07-13-07-95c3: the home page painted its view-mode icon
// after a theme change dropped the cache). A theme or DPI change needs no flush:
// size and colors are part of the key, so new entries are rendered and the stale
// ones are simply never looked up again.
void DestroySvgPixmapIconsCache() {
    ListDelete(gSvgPixmapCache);
    gSvgPixmapCache = nullptr;
}
#endif

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/arrow-up.svg
const char* gIconArrowUp =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M12 5l0 14" />
  <path d="M18 11l-6 -6" />
  <path d="M6 11l6 -6" />
</svg>)";

// https://github.com/tabler/tabler-icons/blob/main/icons/outline/home.svg
const char* gIconHome =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" stroke-width="1" stroke="currentColor" fill="none" stroke-linecap="round" stroke-linejoin="round">
  <path d="M5 12l-2 0l9 -9l9 9l-2 0" />
  <path d="M5 12v7a2 2 0 0 0 2 2h10a2 2 0 0 0 2 -2v-7" />
  <path d="M9 21v-6a2 2 0 0 1 2 -2h2a2 2 0 0 1 2 2v6" />
</svg>)";
