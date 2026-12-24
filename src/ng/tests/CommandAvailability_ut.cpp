/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: new in this port. Orig has no test for the command visibility policy;
// here it is the one half of CommandAvailability that is live before the gpui
// menus exist (step 6), so it is worth pinning down.

#include "base/Base.h"

#include "gui/UIModels.h"

#include "Settings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "Commands.h"
#include "CommandAvailability.h"

// must be last to over-write assert()
#include "base/tests/UtAssert.h"

static CommandVisibility MenuVis(int cmdId, const AppCommandCtx& ctx) {
    return GetCommandVisibility(cmdId, ctx, CommandSurface::Menu);
}

static CommandVisibility PaletteVis(int cmdId, const AppCommandCtx& ctx) {
    return GetCommandVisibility(cmdId, ctx, CommandSurface::Palette);
}

void CommandAvailability_UnitTests() {
    // no document: only the whitelist shows
    AppCommandCtx noDoc;
    utassert(MenuVis(CmdNone, noDoc) == CommandVisibility::Hide);
    utassert(MenuVis(CmdOpenFile, noDoc) == CommandVisibility::Show);
    utassert(MenuVis(CmdGoToHomePage, noDoc) == CommandVisibility::Show);
    utassert(PaletteVis(CmdGoToHomePage, noDoc) == CommandVisibility::Show);
    utassert(MenuVis(CmdPrint, noDoc) == CommandVisibility::Hide);
    utassert(MenuVis(CmdTogglePageGrid, noDoc) == CommandVisibility::Hide);
    utassert(MenuVis(CmdToggleTransparencyGrid, noDoc) == CommandVisibility::Hide);
    utassert(PaletteVis(CmdShowSignatures, noDoc) == CommandVisibility::Hide);

    bool remove = false, disable = false;
    GetCommandIdState(&noDoc, CmdPrint, &remove, &disable);
    utassert(remove && !disable);

    AppCommandCtx doc;
    doc.isDocLoaded = true;

    // a command that needs a selection is disabled in a menu and dropped from
    // the palette, which has no room for dead entries
    utassert(MenuVis(CmdCopySelection, doc) == CommandVisibility::Disable);
    utassert(PaletteVis(CmdCopySelection, doc) == CommandVisibility::Hide);
    doc.hasSelection = true;
    utassert(MenuVis(CmdCopySelection, doc) == CommandVisibility::Show);
    utassert(MenuVis(CmdPrintSelection, doc) == CommandVisibility::Show);
    doc.hasTextSelection = true;
    utassert(MenuVis(CmdPrintSelection, doc) == CommandVisibility::Hide);
    doc.hasTextSelection = false;
    doc.allowsPrinting = false;
    utassert(MenuVis(CmdPrintSelection, doc) == CommandVisibility::Disable);
    doc.allowsPrinting = true;

    // a drawn rectangle can be highlighted, but not underlined
    doc.supportsAnnots = true;
    utassert(MenuVis(CmdCreateAnnotHighlight, doc) == CommandVisibility::Disable);
    doc.hasDrawnRectSelection = true;
    utassert(MenuVis(CmdCreateAnnotHighlight, doc) == CommandVisibility::Show);
    utassert(MenuVis(CmdCreateAnnotUnderline, doc) == CommandVisibility::Disable);
    doc.hasDrawnRectSelection = false;
    doc.supportsAnnots = false;
    doc.hasSelection = false;

    // the palette doesn't list itself
    utassert(PaletteVis(CmdCommandPalette, doc) == CommandVisibility::Hide);
    utassert(PaletteVis(CmdInsertTextSnippet, doc) == CommandVisibility::Hide);

    // Keep unavailable Bookmarks commands disabled in menus and out of the palette.
    utassert(MenuVis(CmdToggleBookmarks, doc) == CommandVisibility::Disable);
    utassert(MenuVis(CmdToggleTableOfContents, doc) == CommandVisibility::Disable);
    utassert(PaletteVis(CmdToggleBookmarks, doc) == CommandVisibility::Hide);
    utassert(MenuVis(CmdToggleSidebar, doc) == CommandVisibility::Disable);

    // Favorites can supply a Bookmarks tree for a document without an outline.
    doc.hasSidebarToc = true;
    utassert(MenuVis(CmdToggleBookmarks, doc) == CommandVisibility::Show);
    utassert(MenuVis(CmdToggleTableOfContents, doc) == CommandVisibility::Show);
    utassert(MenuVis(CmdToggleSidebar, doc) == CommandVisibility::Show);
    doc.hasSidebarToc = false;

    utassert(PaletteVis(CmdAutoGenerateTOC, doc) == CommandVisibility::Hide);
    doc.engineKind = kindEngineMupdf;
    utassert(PaletteVis(CmdAutoGenerateTOC, doc) == CommandVisibility::Show);

    // chm / markdown have no page layout to change
    utassert(MenuVis(CmdRotateLeft, doc) == CommandVisibility::Show);
    doc.isChm = true;
    utassert(MenuVis(CmdRotateLeft, doc) == CommandVisibility::Hide);
    utassert(MenuVis(CmdZoomFitPage, doc) == CommandVisibility::Hide);
    utassert(MenuVis(CmdZoomFitByOrientation, doc) == CommandVisibility::Hide);
    utassert(MenuVis(CmdZoom100, doc) == CommandVisibility::Show);
    utassert(MenuVis(CmdSelectCurrentPage, doc) == CommandVisibility::Hide);
    doc.isChm = false;

    // free pan only applies to the fixed-page display model
    utassert(MenuVis(CmdToggleFreePan, doc) == CommandVisibility::Hide);
    doc.isFixedPage = true;
    utassert(MenuVis(CmdToggleFreePan, doc) == CommandVisibility::Show);
    utassert(MenuVis(CmdToggleSidebar, doc) == CommandVisibility::Show);
    utassert(MenuVis(CmdToggleBookmarks, doc) == CommandVisibility::Disable);

    utassert(PaletteVis(CmdMergePDF, doc) == CommandVisibility::Hide);
    doc.isPdf = true;
    utassert(PaletteVis(CmdMergePDF, doc) == CommandVisibility::Show);

    // read from cursor follows the other text-to-speech commands
    utassert(PaletteVis(CmdReadAloudFromCursorPosition, doc) == CommandVisibility::Hide);
    doc.ttsAvailable = true;
    doc.engineKind = kindEngineMupdf;
    utassert(PaletteVis(CmdReadAloudFromCursorPosition, doc) == CommandVisibility::Show);
    doc.isImageCollection = true;
    utassert(PaletteVis(CmdReadAloudFromCursorPosition, doc) == CommandVisibility::Hide);
    utassert(MenuVis(CmdTogglePageGrid, doc) == CommandVisibility::Hide);
    utassert(MenuVis(CmdConfigurePageGrid, doc) == CommandVisibility::Hide);
    utassert(MenuVis(CmdToggleTransparencyGrid, doc) == CommandVisibility::Hide);
    utassert(MenuVis(CmdToggleLinks, doc) == CommandVisibility::Hide);
    utassert(MenuVis(CmdFindFirst, doc) == CommandVisibility::Disable);
    utassert(PaletteVis(CmdFindFirst, doc) == CommandVisibility::Hide);
    utassert(MenuVis(CmdSelectCurrentPage, doc) == CommandVisibility::Hide);
    utassert(MenuVis(CmdTranslateSelectionWithGoogle, doc) == CommandVisibility::Hide);
    utassert(MenuVis(CmdCopySelection, doc) == CommandVisibility::Disable);
    doc.isImageCollection = false;
    doc.isPdf = false;
    utassert(MenuVis(CmdTogglePageGrid, doc) == CommandVisibility::Show);
    utassert(MenuVis(CmdToggleTransparencyGrid, doc) == CommandVisibility::Show);
    utassert(MenuVis(CmdFindFirst, doc) == CommandVisibility::Show);
    utassert(MenuVis(CmdToggleHighlightFormFields, doc) == CommandVisibility::Hide);
    doc.isPdf = true;
    utassert(MenuVis(CmdToggleHighlightFormFields, doc) == CommandVisibility::Show);

    AppCommandCtx comic;
    comic.isDocLoaded = true;
    comic.isFixedPage = true;
    comic.isImageCollection = true;
    comic.engineKind = kindEngineComicBooks;
    utassert(MenuVis(CmdDocumentExtractText, comic) == CommandVisibility::Hide);
    utassert(MenuVis(CmdSaveSearchablePdf, comic) == CommandVisibility::Hide);
    if (!OS_WASM) {
        comic.canRecognizePages = true;
        utassert(MenuVis(CmdDocumentExtractText, comic) == CommandVisibility::Show);
        utassert(MenuVis(CmdSaveSearchablePdf, comic) == CommandVisibility::Show);
        utassert(MenuVis(CmdFindFirst, comic) == CommandVisibility::Disable);
        comic.ocrSearchEnabled = true;
        utassert(MenuVis(CmdFindFirst, comic) == CommandVisibility::Show);
    }

    // annotations need an engine that supports them
    utassert(MenuVis(CmdSaveAnnotations, doc) == CommandVisibility::Hide);
    utassert(PaletteVis(CmdSignWithImage, doc) == CommandVisibility::Hide);
    CommandArg* snippetArg = NewStringArg(kCmdArgText, StrL("One\nTwo"));
    CustomCommand* snippet = CreateCustomCommand({}, CmdInsertTextSnippet, snippetArg, StrL("Two lines"));
    utassert(str::Eq(GetCommandStringArg(snippet, kCmdArgText, {}), StrL("One\nTwo")));
    utassert(PaletteVis(snippet->id, doc) == CommandVisibility::Hide);
    doc.supportsAnnots = true;
    utassert(MenuVis(CmdCreateAnnotImageFromClipboard, doc) == CommandVisibility::Disable);
    static int probes;
    probes = 0;
    doc.clipboardHasImage = [](MainWindow*) {
        probes++;
        return false;
    };
    GetCommandVisibility(CmdZoomIn, doc, CommandSurface::Toolbar);
    doc.supportsAnnots = false;
    utassert(MenuVis(CmdCreateAnnotImageFromClipboard, doc) == CommandVisibility::Hide);
    doc.supportsAnnots = true;
    doc.clipboardReadAsync = true;
    utassert(MenuVis(CmdCreateAnnotImageFromClipboard, doc) == CommandVisibility::Show);
    doc.clipboardReadAsync = false;
    utassert(probes == 0);
    utassert(MenuVis(CmdCreateAnnotImageFromClipboard, doc) == CommandVisibility::Disable);
    utassert(probes == 1);
    utassert(PaletteVis(CmdCreateAnnotImageFromClipboard, doc) == CommandVisibility::Hide);
    doc.clipboardHasImage = [](MainWindow*) { return true; };
    utassert(MenuVis(CmdCreateAnnotImageFromClipboard, doc) == CommandVisibility::Show);
    utassert(PaletteVis(CmdSignWithImage, doc) == CommandVisibility::Show);
    utassert(PaletteVis(snippet->id, doc) == CommandVisibility::Show);
    utassert(MenuVis(CmdSaveAnnotations, doc) == CommandVisibility::Disable);
    doc.hasUnsavedAnnotations = true;
    utassert(MenuVis(CmdSaveAnnotations, doc) == CommandVisibility::Show);

    ReportIf(gFirstCustomCommand != snippet);
    gFirstCustomCommand = snippet->next;
    snippet->next = nullptr;
    FreeCustomCommand(snippet);
}
