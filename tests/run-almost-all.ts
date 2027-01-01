// Fast regular tests: everything except cases whose time is the test
// (print-to-PDF, LaTeX, debounce/CPU/scroll windows, high-zoom tile settle,
// 400-file HTML TOC, restrict.ini exe copies). Those live in run-all.ts.
//
// Tests that only reopen a document are moved to the end and share one process.
// Headless tests run in parallel before the remaining serial UI tests.
// issue-5978 finishes before any other test starts.
//
// Run:  bun tests/run-almost-all.ts [--no-build] [-silent] [-ng] [-exe <SumatraPDF.exe>] [-from <test>]
//       -from resumes at that test: the serial tests before it are skipped
//
// Register a new fast test here. Inherently-slow ones go in tests/run-all.ts.
//
// Not here: issue-6000. Its toolbar-tooltip check needs a live pointer (the
// tooltip is TTF_TRACK and the app places it from GetCursorPos), so it fails
// whenever the session is locked or an RDP connection is closed. Run it by
// hand on an unlocked console: bun tests/issue-6000.ts

import { finishProcessReuse, noteReuseTest, orderForReuse } from "./shared-session.ts";
import { runParallelTests } from "./run-parallel.ts";
import {
  formatDuration,
  resetTestTimes,
  runNamedTests,
  runSuiteMain,
  startSuiteProgress,
  type NamedTest,
  type SuiteOptions,
} from "./util.ts";
import { setTestWindowLayout } from "./winapi.ts";
import { beginSharedControlledSession, endSharedControlledSession } from "./win-automation.ts";
import { testit as customAIUI } from "./custom-ai-ui.ts";
import { testit as customAI } from "./custom-ai.ts";
import { testit as customAISettings } from "./custom-ai-settings.ts";
import { testit as customAITranslate } from "./custom-ai-translate.ts";
import { testit as translateTargetLanguage } from "./translate-target-language.ts";
import { testit as translateTooltip } from "./translate-tooltip.ts";
import { testit as issue1909 } from "./issue-1909.ts";
import { testit as issue6468 } from "./issue-6468.ts";
import { testit as ngEmbedded } from "./ng-embedded.ts";
import { testit as formJsThrow } from "./form-js-throw.ts";
import { testit as appUnitTests } from "./app-unit-tests.ts";
import { testit as cliAutomation } from "./cli-automation.ts";
import { testit as issue5844 } from "./issue-5844.ts";
import { testit as issue1809 } from "./issue-1809.ts";
import { testit as issue4398 } from "./issue-4398.ts";
import { testit as issue6346 } from "./issue-6346.ts";
import { testit as issue750 } from "./issue-750.ts";
import { testit as issue6039 } from "./issue-6039.ts";
import { testit as issue3744 } from "./issue-3744.ts";
import { testit as issue4986 } from "./issue-4986.ts";
import { testit as issue4973 } from "./issue-4973.ts";
import { testit as issue6240 } from "./issue-6240.ts";
import { testit as issue6241 } from "./issue-6241.ts";
import { testit as issue6288 } from "./issue-6288.ts";
import { testit as issue5718 } from "./issue-5718.ts";
import { testit as issue5734 } from "./issue-5734.ts";
import { testit as issue5736 } from "./issue-5736.ts";
import { testit as issue5529 } from "./issue-5529.ts";
import { testit as issue2629 } from "./issue-2629.ts";
import { testit as issue4684 } from "./issue-4684.ts";
import { testit as issue6302 } from "./issue-6302.ts";
import { testit as issue5922 } from "./issue-5922.ts";
import { testit as issue5924 } from "./issue-5924.ts";
import { testit as issue5926 } from "./issue-5926.ts";
import { testit as issue1914 } from "./issue-1914.ts";
import { testit as issue2799 } from "./issue-2799.ts";
import { testit as issue6190 } from "./issue-6190.ts";
import { testit as issue6201 } from "./issue-6201.ts";
import { testit as issue6194 } from "./issue-6194.ts";
import { testit as inkAnnotationBounds } from "./ink-annotation-bounds.ts";
import { testit as issue6197 } from "./issue-6197.ts";
import { testit as findWildcards } from "./find-wildcards.ts";
import { testit as findMatchSelect } from "./issue-find-match-select.ts";
import { testit as comparePdf } from "./compare-pdf.ts";
import { testit as splitView } from "./issue-2810.ts";
import { testit as findInFiles } from "./find-in-files.ts";
import { testit as findResultsSorted } from "./find-results-sorted.ts";
import { testit as findScrollbarMarkers } from "./find-scrollbar-markers.ts";
import { testit as findWindowLayout } from "./find-window-layout.ts";
import { testit as findUiState } from "./find-ui-state.ts";
import { testit as gotoPageWordAfterFind } from "./goto-page-word-after-find.ts";
import { testit as issue5874 } from "./issue-5874.ts";
import { testit as issue6055 } from "./issue-6055.ts";
import { testit as sessionRestoreSearch } from "./session-restore-search.ts";
import { testit as issue2252 } from "./issue-2252.ts";
import { testit as issue5869 } from "./issue-5869.ts";
import { testit as issue5881 } from "./issue-5881.ts";
import { testit as rectSelectionDrag } from "./rect-selection-drag.ts";
import { testit as issue5938 } from "./issue-5938.ts";
import { testit as issue1085 } from "./issue-1085.ts";
import { testit as issue2873 } from "./issue-2873.ts";
import { testit as issue5937 } from "./issue-5937.ts";
import { testit as issue5407 } from "./issue-5407.ts";
import { testit as issue1744 } from "./issue-1744.ts";
import { testit as issue6227 } from "./issue-6227.ts";
import { testit as issue4705 } from "./issue-4705.ts";
import { testit as ghsaJf4vRw66J4w2 } from "./security-ghsa-jf4v-rw66-j4w2.ts";
import { testit as issue3731 } from "./issue-3731.ts";
import { testit as issue5095 } from "./issue-5095.ts";
import { testit as customizeToolbar } from "./customize-toolbar.ts";
import { testit as customStamps } from "./custom-stamps.ts";
import { testit as addComment } from "./add-comment.ts";
import { testit as commentHover } from "./comment-hover.ts";
import { testit as commentHoverCitation } from "./comment-hover-citation.ts";
import { testit as commentEditorScrollbar } from "./comment-editor-scrollbar.ts";
import { testit as annotMarkLines } from "./annot-mark-lines.ts";
import { testit as issue5751 } from "./issue-5751.ts";
import { testit as issue5780 } from "./issue-5780.ts";
import { testit as issue2254 } from "./issue-2254.ts";
import { testit as issue1846 } from "./issue-1846.ts";
import { testit as xmpProperties } from "./xmp-properties.ts";
import { testit as epubMetadataProperties } from "./epub-metadata-properties.ts";
import { testit as issue5950 } from "./issue-5950.ts";
import { testit as issue5993 } from "./issue-5993.ts";
import { testit as issue5845 } from "./issue-5845.ts";
import { testit as issue5870 } from "./issue-5870.ts";
import { testit as issue6199 } from "./issue-6199.ts";
import { testit as issue6216 } from "./issue-6216.ts";
import { testit as comicFitPageRelayout } from "./comic-fit-page-relayout.ts";
import { testit as issue6225 } from "./issue-6225.ts";
import { testit as issue6244 } from "./issue-6244.ts";
import { testit as issue6246 } from "./issue-6246.ts";
import { testit as issue6247 } from "./issue-6247.ts";
import { testit as issue6250 } from "./issue-6250.ts";
import { testit as citationHoverSize } from "./citation-hover-size.ts";
import { testit as issue6252 } from "./issue-6252.ts";
import { testit as issue6429 } from "./issue-6429.ts";
import { testit as issue6431 } from "./issue-6431.ts";
import { testit as issue6433 } from "./issue-6433.ts";
import { testit as aiChatMath } from "./ai-chat-math.ts";
import { testit as issue6614 } from "./issue-6614.ts";
import { testit as redactActualText } from "./redact-actualtext.ts";
import { testit as txtEncoding } from "./txt-encoding.ts";
import { testit as htmlTocTargets } from "./html-toc-targets.ts";
import { testit as pdfDestRotated } from "./pdf-dest-rotated.ts";
import { testit as pdfSignWidgetError } from "./pdf-sign-widget-error.ts";
import { testit as svgImageSubarea } from "./svg-image-subarea.ts";
import { testit as pdfPasswordField } from "./pdf-password-field.ts";
import { testit as pdfComboDisplay } from "./pdf-combo-display.ts";
import { testit as htmlRelativeImages } from "./html-relative-images.ts";
import { testit as pdfTtcFontFaces } from "./pdf-ttc-font-faces.ts";
import { testit as pdfTounicodeSurrogates } from "./pdf-tounicode-surrogates.ts";
import { testit as txtChaptersToc } from "./txt-chapters-toc.ts";
import { testit as comicInfoXml } from "./comicinfo-xml.ts";
import { testit as pdfAbandonFontCache } from "./pdf-abandon-font-cache.ts";
import { testit as pdfFormResetAppearance } from "./pdf-form-reset-appearance.ts";
import { testit as pdfScriptRadioValue } from "./pdf-script-radio-value.ts";
import { testit as mdHeadingAnchors } from "./md-heading-anchors.ts";
import { testit as pdfFieldMixedScripts } from "./pdf-field-mixed-scripts.ts";
import { testit as svgImageAspect } from "./svg-image-aspect.ts";
import { testit as svgContentSniff } from "./svg-content-sniff.ts";
import { testit as issue6407 } from "./issue-6407.ts";
import { testit as issue6435 } from "./issue-6435.ts";
import { testit as issue6437 } from "./issue-6437.ts";
import { testit as issue6439 } from "./issue-6439.ts";
import { testit as convertEpubToPdf } from "./convert-epub-to-pdf.ts";
import { testit as rtf } from "./rtf.ts";
import { testit as installerDesktopShortcut } from "./installer-desktop-shortcut.ts";
import { testit as issue4291 } from "./issue-4291.ts";
import { testit as issue6271 } from "./issue-6271.ts";
import { testit as issue3755 } from "./issue-3755.ts";
import { testit as precisionTouchpadScroll } from "./precision-touchpad-scroll.ts";
import { testit as issue3862 } from "./issue-3862.ts";
import { testit as issue6248 } from "./issue-6248.ts";
import { testit as officeViewing } from "./office-viewing.ts";
import { testit as docxRendering } from "./docx-rendering.ts";
import { testit as issue6256 } from "./issue-6256.ts";
import { testit as annotNudge } from "./annot-nudge.ts";
import { testit as textSnippets } from "./text-snippets.ts";
import { testit as signWithImage } from "./sign-with-image.ts";
import { testit as alwaysShowSidebar } from "./always-show-sidebar.ts";
import { testit as ghsaP2ph2rvmQ37m } from "./security-ghsa-p2ph-2rvm-q37m.ts";
import { testit as ghsa5wm7225j9qcj } from "./security-ghsa-5wm7-225j-9qcj.ts";
import { testit as ghsa3w4jf76fp29f } from "./security-ghsa-3w4j-f76f-p29f.ts";
import { testit as issue6365 } from "./issue-6365.ts";
import { testit as issue6378 } from "./issue-6378.ts";
import { testit as issue6380 } from "./issue-6380.ts";
import { testit as issue6379 } from "./issue-6379.ts";
import { testit as markdownPathTraversal } from "./markdown-path-traversal.ts";
import { testit as issue4753 } from "./issue-4753.ts";
import { testit as issue4055 } from "./issue-4055.ts";
import { testit as issue2165 } from "./issue-2165.ts";
import { testit as issue3472 } from "./issue-3472.ts";
import { testit as pdfDecryptRememberedKey } from "./pdf-decrypt-remembered-key.ts";
import { testit as pdfToolsEncrypted } from "./pdf-tools-encrypted.ts";
import { testit as pdfToolsUnsavedAnnots } from "./pdf-tools-unsaved-annots.ts";
import { testit as pdfRemovePermissions } from "./pdf-remove-permissions.ts";
import { testit as tocLocateFiltered } from "./toc-locate-filtered.ts";
import { testit as passwordDialogReuseInstance } from "./password-dialog-reuse-instance.ts";
import { testit as pdfOnlyMenuItems } from "./pdf-only-menu-items.ts";
import { testit as issue2258 } from "./issue-2258.ts";
import { testit as issue2737 } from "./issue-2737.ts";
import { testit as issue6030 } from "./issue-6030.ts";
import { testit as issue6050 } from "./issue-6050.ts";
import { testit as issue6265 } from "./issue-6265.ts";
import { testit as issue6266 } from "./issue-6266.ts";
import { testit as issue4788 } from "./issue-4788.ts";
import { testit as brightnessSecondWindow } from "./brightness-second-window.ts";
import { testit as ngDialogSecondWindow } from "./ng-dialog-second-window.ts";
import { testit as ngDialogKeysOtherWindow } from "./ng-dialog-keys-other-window.ts";
import { testit as issue6359 } from "./issue-6359.ts";
import { testit as issue6360 } from "./issue-6360.ts";
import { testit as issue6441 } from "./issue-6441.ts";
import { testit as issue6442 } from "./issue-6442.ts";
import { testit as issue6444 } from "./issue-6444.ts";
import { testit as epubImagePreview } from "./epub-image-preview.ts";
import { testit as mouseMode } from "./mouse-mode.ts";
import { testit as commandNamesLanguage } from "./command-names-language.ts";
import { testit as issue6835 } from "./issue-6835.ts";
import { testit as toolbarModeSettings } from "./toolbar-mode-settings.ts";
import { testit as issue6361 } from "./issue-6361.ts";
import { testit as cadBlacklistedProducer } from "./cad-blacklisted-producer.ts";
import { testit as issue6362 } from "./issue-6362.ts";
import { testit as issue6276 } from "./issue-6276.ts";
import { testit as sumatrapdfToolProxy } from "./sumatrapdf-tool-proxy.ts";
import { testit as issue6279 } from "./issue-6279.ts";
import { testit as issue6280 } from "./issue-6280.ts";
import { testit as pdfScript } from "./pdf-script.ts";
import { testit as issue6323 } from "./issue-6323.ts";
import { testit as issue6269 } from "./issue-6269.ts";
import { testit as issue6270 } from "./issue-6270.ts";
import { testit as issue5911 } from "./issue-5911.ts";
import { testit as issue6088 } from "./issue-6088.ts";
import { testit as annotColorDropdown } from "./annot-color-dropdown.ts";
import { testit as inkThickness } from "./ink-thickness.ts";
import { testit as issue6388 } from "./issue-6388.ts";
import { testit as issue6385 } from "./issue-6385.ts";
import { testit as issue6469 } from "./issue-6469.ts";
import { testit as issue6470 } from "./issue-6470.ts";
import { testit as issue6474 } from "./issue-6474.ts";
import { testit as pdfSize } from "./pdf-size.ts";
import { testit as pdfEditTools } from "./pdf-edit-tools.ts";
import { testit as verticalTabs } from "./vertical-tabs.ts";
import { testit as issue6476 } from "./issue-6476.ts";
import { testit as issue6803 } from "./issue-6803.ts";
import { testit as issue6462 } from "./issue-6462.ts";
import { testit as issue6480 } from "./issue-6480.ts";
import { testit as issue6481 } from "./issue-6481.ts";
import { testit as autoScrollExtras } from "./auto-scroll-extras.ts";
import { testit as toolbarWrap } from "./toolbar-wrap.ts";
import { testit as reopenClosedWindow } from "./reopen-closed-window.ts";
import { testit as tabGroupAutoSync } from "./tab-group-autosync.ts";
import { testit as translateDialogOwner } from "./translate-dialog-owner.ts";
import { testit as notifGroups } from "./notif-groups.ts";
import { testit as tabGroupsClosePaint } from "./tab-groups-close-paint.ts";
import { testit as ddeReuseEmptyWindow } from "./dde-reuse-empty-window.ts";
import { testit as tabGroupEmptyPath } from "./tab-group-empty-path.ts";
import { testit as replaceImage } from "./replace-image.ts";
import { testit as readColumns } from "./read-columns.ts";
import { testit as issue6486 } from "./issue-6486.ts";
import { testit as startupWindowShown } from "./startup-window-shown.ts";
import { testit as noExternalLaunch } from "./no-external-launch.ts";
import { testit as homePageMacDelete } from "./home-page-mac-delete.ts";
import { testit as macNativeFullscreen } from "./mac-native-fullscreen.ts";
import { testit as closeWindow } from "./close-window.ts";
import { testit as dialogOwnerClosed } from "./dialog-owner-closed.ts";
import { testit as pdfStampDialog } from "./pdf-stamp-dialog.ts";
import { testit as pdfLayoutDialog } from "./pdf-layout-dialog.ts";
import { testit as issue4184 } from "./issue-4184.ts";
import { testit as issue4184Automatic } from "./issue-4184-automatic.ts";
import { testit as issue4184Layout } from "./issue-4184-layout.ts";
import { testit as issue6487 } from "./issue-6487.ts";
import { testit as issue6488 } from "./issue-6488.ts";
import { testit as issue6489 } from "./issue-6489.ts";
import { testit as issue6490 } from "./issue-6490.ts";
import { testit as issue6491 } from "./issue-6491.ts";
import { testit as issue6578 } from "./issue-6578.ts";
import { testit as issue6579 } from "./issue-6579.ts";
import { testit as issue6630 } from "./issue-6630.ts";
import { testit as issue6631 } from "./issue-6631.ts";
import { testit as issue6639 } from "./issue-6639.ts";
import { testit as issue6640 } from "./issue-6640.ts";
import { testit as issue6644 } from "./issue-6644.ts";
import { testit as issue4305 } from "./issue-4305.ts";
import { testit as issue6677 } from "./issue-6677.ts";
import { testit as issue6678 } from "./issue-6678.ts";
import { testit as issue6683 } from "./issue-6683.ts";
import { testit as issue6684 } from "./issue-6684.ts";
import { testit as issue6687 } from "./issue-6687.ts";
import { testit as issue6645 } from "./issue-6645.ts";
import { testit as issue6647 } from "./issue-6647.ts";
import { testit as issue6650 } from "./issue-6650.ts";
import { testit as issue6651 } from "./issue-6651.ts";
import { testit as issue6653 } from "./issue-6653.ts";
import { testit as issue6654 } from "./issue-6654.ts";
import { testit as issue6655 } from "./issue-6655.ts";
import { testit as issue6656 } from "./issue-6656.ts";
import { testit as issue6658 } from "./issue-6658.ts";
import { testit as issue6660 } from "./issue-6660.ts";
import { testit as issue6663 } from "./issue-6663.ts";
import { testit as issue6632 } from "./issue-6632.ts";
import { testit as issue6633 } from "./issue-6633.ts";
import { testit as issue6689 } from "./issue-6689.ts";
import { testit as issue6635 } from "./issue-6635.ts";
import { testit as issue6636 } from "./issue-6636.ts";
import { testit as issue6492 } from "./issue-6492.ts";
import { testit as issue6493 } from "./issue-6493.ts";
import { testit as issue6494 } from "./issue-6494.ts";
import { testit as issue6495 } from "./issue-6495.ts";
import { testit as issue6496 } from "./issue-6496.ts";
import { testit as issue1139 } from "./issue-1139.ts";
import { testit as issue6497 } from "./issue-6497.ts";
import { testit as issue6221 } from "./issue-6221.ts";
import { testit as issue6505 } from "./issue-6505.ts";
import { testit as issue6506 } from "./issue-6506.ts";
import { testit as issue6618 } from "./issue-6618.ts";
import { testit as issue6619 } from "./issue-6619.ts";
import { testit as issue6620 } from "./issue-6620.ts";
import { testit as issue6623 } from "./issue-6623.ts";
import { testit as issue6624 } from "./issue-6624.ts";
import { testit as startupPageAfterSession } from "./startup-page-after-session.ts";
import { testit as copyJoinLines } from "./copy-join-lines.ts";
import { testit as tabSwitchEndsModes } from "./tab-switch-ends-modes.ts";
import { testit as scrollbarCaptureLoss } from "./scrollbar-capture-loss.ts";
import { testit as nextFileSavePrompt } from "./next-file-save-prompt.ts";
import { testit as savePromptFails } from "./save-prompt-fails.ts";
import { testit as backgroundTabReload } from "./background-tab-reload.ts";
import { testit as refhoverLineno } from "./refhover-lineno.ts";
import { testit as refhoverFootnote } from "./refhover-footnote.ts";
import { testit as refhoverColumn } from "./refhover-column.ts";
import { testit as refhoverFlushleft } from "./refhover-flushleft.ts";
import { testit as autoReloadBackground } from "./auto-reload-background.ts";
import { testit as sessionRestoreBrokenFile } from "./session-restore-broken-file.ts";
import { testit as slideshow } from "./slideshow.ts";
import { testit as tabSwitchPresentation } from "./tab-switch-presentation.ts";
import { testit as reloadKeepsFullscreenLayout } from "./reload-keeps-fullscreen-layout.ts";
import { testit as fullscreenDisplayChange } from "./fullscreen-display-change.ts";
import { testit as dpiDisplayChange } from "./dpi-display-change.ts";
import { testit as presentationActivatingClick } from "./presentation-activating-click.ts";
import { testit as closeWindowWithDialog } from "./close-window-with-dialog.ts";
import { testit as closeWindowWithFrameDialog } from "./close-window-with-frame-dialog.ts";
import { testit as captionCaptureLoss } from "./caption-capture-loss.ts";
import { testit as menuBarArmedDeactivate } from "./menu-bar-armed-deactivate.ts";
import { testit as issue6509 } from "./issue-6509.ts";
import { testit as issue6517 } from "./issue-6517.ts";
import { testit as issue3940 } from "./issue-3940.ts";
import { testit as issue6520 } from "./issue-6520.ts";
import { testit as pdfPageAndBookmarkEditing } from "./pdf-page-and-bookmark-editing.ts";
import { testit as pdfPageAdjustment } from "./pdf-page-adjustment.ts";
import { testit as pdfSearchable } from "./pdf-searchable.ts";
import { testit as issue6522 } from "./issue-6522.ts";
import { testit as issue6537 } from "./issue-6537.ts";
import { testit as issue6539 } from "./issue-6539.ts";
import { testit as issue6541 } from "./issue-6541.ts";
import { testit as issue6540 } from "./issue-6540.ts";
import { testit as issue6570 } from "./issue-6570.ts";
import { testit as issue6542 } from "./issue-6542.ts";
import { testit as toggleStateArg } from "./toggle-state-arg.ts";
import { testit as discussion6543 } from "./discussion-6543.ts";
import { testit as discussion3023 } from "./discussion-3023.ts";
import { testit as issue6544 } from "./issue-6544.ts";
import { testit as issue6549 } from "./issue-6549.ts";
import { testit as issue6550 } from "./issue-6550.ts";
import { testit as issue6551 } from "./issue-6551.ts";
import { testit as issue6556 } from "./issue-6556.ts";
import { testit as issue6534 } from "./issue-6534.ts";
import { testit as issue6558 } from "./issue-6558.ts";
import { testit as issue6561 } from "./issue-6561.ts";
import { testit as issue6563 } from "./issue-6563.ts";
import { testit as issue6565 } from "./issue-6565.ts";
import { testit as issue6566 } from "./issue-6566.ts";
import { testit as issue6521 } from "./issue-6521.ts";
import { testit as issue6560 } from "./issue-6560.ts";
import { testit as issue6709 } from "./issue-6709.ts";
import { testit as issue6705 } from "./issue-6705.ts";
import { testit as issue6804 } from "./issue-6804.ts";
import { testit as issue6712 } from "./issue-6712.ts";
import { testit as issue6567 } from "./issue-6567.ts";
import { testit as issue6568 } from "./issue-6568.ts";
import { testit as issue5884 } from "./issue-5884.ts";
import { testit as f7EndsPlacement } from "./f7-ends-placement.ts";
import { testit as findUiOneAtATime } from "./find-ui-one-at-a-time.ts";
import { testit as issue6477 } from "./issue-6477.ts";
import { testit as issue6137Contents } from "./issue-6137-contents.ts";
import { testit as issue6093 } from "./issue-6093.ts";
import { testit as toolbarHoverDropdown } from "./toolbar-hover-dropdown.ts";
import { testit as toolbarRightClick } from "./toolbar-right-click.ts";
import { testit as staleBuildDirFuture } from "./stale-build-dir-future.ts";
import { testit as saveAnnotsSamePath } from "./save-annots-same-path.ts";
import { testit as issue6095 } from "./issue-6095.ts";
import { testit as epubRelayoutStalePage } from "./epub-relayout-stale-page.ts";
import { testit as epubRestyleFitContent } from "./epub-restyle-fit-content.ts";
import { testit as epubQuitDuringLayout } from "./epub-quit-during-layout.ts";
import { testit as issue6305 } from "./issue-6305.ts";
import { testit as epubThemeRestyle } from "./epub-theme-restyle.ts";
import { testit as showChaptersInEbooks } from "./show-chapters-in-ebooks.ts";
import { testit as embeddedImageAttachment } from "./embedded-image-attachment.ts";
import { testit as dragOutAttachmentTab } from "./drag-out-attachment-tab.ts";
import { testit as ttsEngineCrashRecovery } from "./tts-engine-crash-recovery.ts";
import { testit as readAloudCloseDuringSpeak } from "./read-aloud-close-during-speak.ts";
import { testit as readAloudRestyleStalePage } from "./read-aloud-restyle-stale-page.ts";
import { testit as readAloudLazyChapters } from "./read-aloud-lazy-chapters.ts";
import { testit as readAloudLazyVoices } from "./read-aloud-lazy-voices.ts";
import { testit as readAloudEpubNarration } from "./read-aloud-epub-narration.ts";
import { testit as lazyTabStateAfterSave } from "./lazy-tab-state-after-save.ts";
import { testit as sessionKeptBySettingsMigration } from "./session-kept-by-settings-migration.ts";
import { testit as sessionRestoreEmptyWindow } from "./session-restore-empty-window.ts";
import { testit as lazyTabSelectPaint } from "./lazy-tab-select-paint.ts";
import { testit as lazyTabSavedPage } from "./lazy-tab-saved-page.ts";
import { testit as settingsTruncatedBackup } from "./settings-truncated-backup.ts";
import { testit as pendingTabFreedSessionState } from "./pending-tab-freed-session-state.ts";
import { testit as formJsNoStderr } from "./form-js-no-stderr.ts";
import { testit as closeTabDuringPlacement } from "./close-tab-during-placement.ts";
import { testit as migrateTabDuringPlacement } from "./migrate-tab-during-placement.ts";
import { testit as closeTabDuringContentEdit } from "./close-tab-during-content-edit.ts";
import { testit as switchTabDuringContentEdit } from "./switch-tab-during-content-edit.ts";
import { testit as toggleZoomFailedTab } from "./toggle-zoom-failed-tab.ts";
import { testit as restoreChmMissingTab } from "./restore-chm-missing-tab.ts";
import { testit as restoreSessionCloseReentry } from "./restore-session-close-reentry.ts";
import { testit as openSlowDrive } from "./open-slow-drive.ts";
import { testit as issue6117 } from "./issue-6117.ts";
import { testit as issue6118 } from "./issue-6118.ts";
import { testit as issue6120 } from "./issue-6120.ts";
import { testit as issue6123 } from "./issue-6123.ts";
import { testit as customZoomDialog } from "./custom-zoom-dialog.ts";
import { testit as sumatrapdfWebDialog } from "./sumatrapdf-web-dialog.ts";
import { testit as sumatrapdfWebHome } from "./sumatrapdf-web-home.ts";
import { testit as serverSyncHash } from "./server-sync-hash.ts";
import { testit as serverSyncMatch } from "./server-sync-match.ts";
import { testit as serverSyncCache } from "./server-sync-cache.ts";
import { testit as imagesToPdf } from "./images-to-pdf.ts";
import { testit as exportAnnotations } from "./export-annotations.ts";
import { testit as locateFile } from "./locate-file.ts";
import { testit as issue1106 } from "./issue-1106.ts";
import { testit as issue814 } from "./issue-814.ts";
import { testit as issue1422 } from "./issue-1422.ts";
import { testit as issue6151 } from "./issue-6151.ts";
import { testit as issue6161 } from "./issue-6161.ts";
import { testit as issue1438 } from "./issue-1438.ts";
import { testit as issue1136 } from "./issue-1136.ts";
import { testit as issue893 } from "./issue-893.ts";
import { testit as findF4Shortcut } from "./find-f4-shortcut.ts";
import { testit as issue6706 } from "./issue-6706.ts";
import { testit as issue6715 } from "./issue-6715.ts";
import { testit as verticalPunctuation } from "./vertical-punctuation.ts";
import { testit as issue6721 } from "./issue-6721.ts";
import { testit as issue6722 } from "./issue-6722.ts";
import { testit as issue6723 } from "./issue-6723.ts";
import { testit as issue6725 } from "./issue-6725.ts";
import { testit as issue6733 } from "./issue-6733.ts";
import { testit as issue6735 } from "./issue-6735.ts";
import { testit as issue6736 } from "./issue-6736.ts";
import { testit as issue6737 } from "./issue-6737.ts";
import { testit as issue6738 } from "./issue-6738.ts";
import { testit as issue6790 } from "./issue-6790.ts";
import { testit as issue6745 } from "./issue-6745.ts";
import { testit as issue6747 } from "./issue-6747.ts";
import { testit as issue6748 } from "./issue-6748.ts";
import { testit as issue6749 } from "./issue-6749.ts";
import { testit as issue6752 } from "./issue-6752.ts";
import { testit as issue6809 } from "./issue-6809.ts";
import { testit as issue6812 } from "./issue-6812.ts";
import { testit as issue6823 } from "./issue-6823.ts";
import { testit as issue6824 } from "./issue-6824.ts";
import { testit as issue6826 } from "./issue-6826.ts";
import { testit as issue6827 } from "./issue-6827.ts";
import { testit as issue6836 } from "./issue-6836.ts";
import { testit as issue6828 } from "./issue-6828.ts";
import { testit as issue6754 } from "./issue-6754.ts";
import { testit as issue6757 } from "./issue-6757.ts";
import { testit as findHistoryAltDown } from "./find-history-alt-down.ts";
import { testit as issue1699 } from "./issue-1699.ts";
import { testit as issue3585 } from "./issue-3585.ts";
import { testit as issue1998 } from "./issue-1998.ts";
import { testit as issue2199 } from "./issue-2199.ts";
import { testit as issue3560 } from "./issue-3560.ts";
import { testit as issue3591 } from "./issue-3591.ts";
import { testit as issue4545 } from "./issue-4545.ts";
import { testit as issue4576 } from "./issue-4576.ts";
import { testit as issue5850 } from "./issue-5850.ts";

import { testit as issue6028 } from "./issue-6028.ts";
import { testit as issue6228 } from "./issue-6228.ts";
import { testit as issue6230 } from "./issue-6230.ts";
import { testit as issue6232 } from "./issue-6232.ts";
import { testit as issue6232Filter } from "./issue-6232-filter.ts";
import { testit as issue6232Refresh } from "./issue-6232-refresh.ts";
import { testit as issue6232PathEdit } from "./issue-6232-path-edit.ts";
import { testit as issue6234 } from "./issue-6234.ts";
import { testit as issue6236 } from "./issue-6236.ts";
import { testit as issue6414 } from "./issue-6414.ts";
import { testit as issue5817 } from "./issue-5817.ts";
import { testit as issue6238 } from "./issue-6238.ts";
import { testit as issue1841 } from "./issue-1841.ts";
import { testit as sidebarHideDropsFocus } from "./sidebar-hide-drops-focus.ts";
import { testit as hiddenTextFieldDropsFocus } from "./hidden-text-field-drops-focus.ts";
import { testit as renderSelections8bpp } from "./render-selections-8bpp.ts";
import { testit as epubNoUnclosedDevice } from "./epub-no-unclosed-device.ts";
import { testit as issue6224 } from "./issue-6224.ts";
import { testit as issue6062 } from "./issue-6062.ts";
import { testit as issue5969 } from "./issue-5969.ts";
import { testit as issue5867 } from "./issue-5867.ts";
import { testit as issue5899 } from "./issue-5899.ts";
import { testit as issue5907 } from "./issue-5907.ts";
import { testit as settingsPersist } from "./settings-persist.ts";
import { testit as issue5970 } from "./issue-5970.ts";
import { testit as homeFontSize } from "./home-font-size.ts";
import { testit as homeMetadata } from "./home-metadata.ts";
import { testit as paragraphFocus } from "./paragraph-focus.ts";
import { testit as markdownArchive } from "./markdown-archive.ts";
import { testit as readModeLayout } from "./read-mode-layout.ts";
import { testit as readModeTranslation } from "./read-mode-translation.ts";
import { testit as aiCitations } from "./ai-citations.ts";
import { testit as epubFolder } from "./epub-folder.ts";
import { testit as floatingFavorites } from "./floating-favorites.ts";
import { testit as homeTabGroups } from "./home-tab-groups.ts";
import { testit as homePin } from "./home-pin.ts";
import { testit as homeThemeIcons } from "./home-theme-icons.ts";
import { testit as issue5971 } from "./issue-5971.ts";
import { testit as issue5933 } from "./issue-5933.ts";
import { testit as issue6037 } from "./issue-6037.ts";
import { testit as issue6043 } from "./issue-6043.ts";
import { testit as issue6045 } from "./issue-6045.ts";
import { testit as issue6046 } from "./issue-6046.ts";
import { testit as issue6048 } from "./issue-6048.ts";
import { testit as issue6054 } from "./issue-6054.ts";
import { testit as favoritesMenu } from "./favorites-menu.ts";
import { testit as editFavorites } from "./edit-favorites.ts";
import { testit as tocExpandChapter } from "./toc-expand-chapter.ts";
import { testit as fileMenuSendByEmail } from "./file-menu-send-by-email.ts";
import { testit as favoritesTabAfterDocumentClose } from "./favorites-tab-after-document-close.ts";
import { testit as movePolygonPolylineInk } from "./move-polygon-polyline-ink.ts";

import { testit as pdfEditToolbarInteraction } from "./pdf-edit-toolbar-interaction.ts";
import { testit as annotCopyPaste } from "./annot-copy-paste.ts";
import { testit as annotFilterCloseTab } from "./annot-filter-close-tab.ts";
import { testit as annotFilterCloseWindow } from "./annot-filter-close-window.ts";
import { testit as annotFilterSave } from "./annot-filter-save.ts";
import { testit as externalChangeAfterSave } from "./external-change-after-save.ts";
import { testit as issue6136 } from "./issue-6136.ts";
import { testit as issueTrimMargins } from "./issue-trim-margins.ts";
import { testit as trimEmptyMarginsRestore } from "./trim-empty-margins-restore.ts";
import { testit as transDlRetry } from "./trans-dl-retry.ts";
import { testit as translationConsistency } from "./translation-consistency.ts";
import { testit as trimTopBottom } from "./trim-top-bottom.ts";
import { testit as editContent } from "./edit-content.ts";
import { testit as trimDialog } from "./trim-dialog.ts";
import { testit as annotFilterSyntax } from "./annot-filter-syntax.ts";
import { testit as annotListExpanded } from "./annot-list-expanded.ts";
import { testit as annotNextPrev } from "./annot-next-prev.ts";
import { testit as typePageNumber } from "./type-page-number.ts";
import { testit as fitWidthNoHScroll } from "./fit-width-no-hscroll.ts";
import { testit as annotNoteSplitter } from "./annot-note-splitter.ts";
import { testit as annotCutPaste } from "./annot-cut-paste.ts";
import { testit as ctxMenuReload } from "./ctx-menu-reload.ts";
import { testit as tabCtxMenuClose } from "./tab-ctx-menu-close.ts";
import { testit as ctxMenuPick } from "./ctx-menu-pick.ts";
import { testit as homeTwoWindows } from "./home-two-windows.ts";
import { testit as annotUndoRedo } from "./annot-undo-redo.ts";
import { testit as annotUndoOneStep } from "./annot-undo-one-step.ts";
import { testit as textAnnotationPlacement } from "./text-annotation-placement.ts";
import { testit as freeTextAnnotationPlacement } from "./free-text-annotation-placement.ts";
import { testit as freeTextEditToolbar } from "./free-text-edit-toolbar.ts";
import { testit as annotRevisionCloud } from "./annot-revision-cloud.ts";
import { testit as editMenu } from "./edit-menu.ts";
import { testit as inkShapeSnap } from "./ink-shape-snap.ts";
import { testit as fitContentWhiteFill } from "./fit-content-white-fill.ts";
import { testit as openAnotherCopy } from "./open-another-copy.ts";
import { testit as nightLight } from "./night-light.ts";
import { testit as touchTabTooltip } from "./touch-tab-tooltip.ts";
import { testit as issue3489 } from "./issue-3489.ts";
import { testit as freeTextEditZoom } from "./free-text-edit-zoom.ts";
import { testit as issue6198 } from "./issue-6198.ts";
import { testit as createAnnotEntersEditMode } from "./create-annot-enters-edit-mode.ts";
import { testit as issue6111 } from "./issue-6111.ts";
import { testit as annotListPlacement } from "./annot-list-placement.ts";
import { testit as issue6675 } from "./issue-6675.ts";
import { testit as duplicateTabPosition } from "./duplicate-tab-position.ts";
import { testit as duplicateTabView } from "./duplicate-tab-view.ts";
import { testit as thumbnailCacheDir } from "./thumbnail-cache-dir.ts";
import { testit as thumbnailLastRead } from "./thumbnail-last-read.ts";
import { testit as reuseInstanceSettingsFlags } from "./reuse-instance-settings-flags.ts";
import { testit as toolbarTooltipDeactivate } from "./toolbar-tooltip-deactivate.ts";
import { testit as settingsUpgrade } from "./settings-upgrade.ts";
import { testit as homeSortByClosed } from "./home-sort-by-closed.ts";
import { testit as clearHistoryFavorites } from "./clear-history-favorites.ts";
import { testit as synctexPageBreak } from "./synctex-page-break.ts";
import { testit as discussion3446Fitr } from "./discussion-3446-fitr.ts";
import { testit as discussion3446Eplan } from "./discussion-3446-eplan.ts";
import { testit as shortcutsReload } from "./shortcuts-reload.ts";
import { testit as shortcutTab } from "./shortcut-tab.ts";
import { testit as shortcutInFindBox } from "./shortcut-in-find-box.ts";
import { testit as exitEditPdfDeselects } from "./exit-edit-pdf-deselects.ts";
import { testit as freeTextInPlaceEdit } from "./free-text-in-place-edit.ts";
import { testit as freeTextRotatedView } from "./free-text-rotated-view.ts";
import { testit as issue6387 } from "./issue-6387.ts";
import { testit as issue6604 } from "./issue-6604.ts";
import { testit as annotMoveableTypes } from "./annot-moveable-types.ts";
import { testit as stampCaretAnnotationPlacement } from "./stamp-caret-annotation-placement.ts";
import { testit as issue6103 } from "./issue-6103.ts";
import { testit as issue4276 } from "./issue-4276.ts";
import { testit as issue6112 } from "./issue-6112.ts";
import { testit as lineAnnotationPlacement } from "./line-annotation-placement.ts";
import { testit as polylineAnnotationPlacement } from "./polyline-annotation-placement.ts";
import { testit as shapeAnnotationPlacement } from "./shape-annotation-placement.ts";
import { testit as redactAnnotations } from "./redact-annotations.ts";
import { testit as inkAnnotationPlacement } from "./ink-annotation-placement.ts";
import { testit as inkGrouping } from "./ink-grouping.ts";
import { testit as inkEraser } from "./ink-eraser.ts";
import { testit as penDrawGestures } from "./pen-draw-gestures.ts";
import { testit as insertBlankPage } from "./insert-blank-page.ts";
import { testit as insertPdfPages } from "./insert-pdf-pages.ts";
import { testit as rotatePdfPage } from "./rotate-pdf-page.ts";
import { testit as toolbarZoomText } from "./toolbar-zoom-text.ts";
import { testit as pdfBookmarkIndent } from "./pdf-bookmark-indent.ts";
import { testit as issue6832 } from "./issue-6832.ts";
import { testit as laserTrail } from "./laser-trail.ts";
import { testit as pdfScriptEvents } from "./pdf-script-events.ts";
import { testit as ctrlTabResize } from "./ctrl-tab-resize.ts";
import { testit as epubHeadingToc } from "./epub-heading-toc.ts";
import { testit as issue5956 } from "./issue-5956.ts";
import { testit as issue6113 } from "./issue-6113.ts";
import { testit as imageOnlyPaletteItems } from "./image-only-palette-items.ts";
import { testit as commandPaletteShortcutFilter } from "./command-palette-shortcut-filter.ts";
import { testit as commandPaletteTyping } from "./command-palette-typing.ts";
import { testit as commandPaletteAltNames } from "./command-palette-alt-names.ts";
import { testit as commandPaletteThumbnails } from "./command-palette-thumbnails.ts";
import { testit as tabOverview } from "./tab-overview.ts";
import { testit as sidebarThumbnails } from "./sidebar-thumbnails.ts";
import { testit as sidebarThumbnailsWheel } from "./sidebar-thumbnails-wheel.ts";
import { testit as issue6070 } from "./issue-6070.ts";
import { testit as issue6372 } from "./issue-6372.ts";
import { testit as issue5890 } from "./issue-5890.ts";
import { testit as wheelWhileClosing } from "./wheel-while-closing.ts";
import { testit as hwheelHome } from "./hwheel-home.ts";
import { testit as tabMenuClose } from "./tab-menu-close.ts";
import { testit as tabDuplicateNoFile } from "./tab-duplicate-no-file.ts";
import { testit as webviewNoLocalAppData } from "./webview-no-local-app-data.ts";
import { testit as tabSelection } from "./tab-selection.ts";
import { testit as tabDragToWindow } from "./tab-drag-to-window.ts";
import { testit as pdfCompressQuality } from "./pdf-compress-quality.ts";
import { testit as nextFileAtEnd } from "./next-file-at-end.ts";
import { testit as notifOverPageInfoBar } from "./notif-over-page-info-bar.ts";
import { testit as exportMarkdown } from "./export-markdown.ts";
import { testit as exportOffice } from "./export-office.ts";
import { testit as readMode } from "./read-mode.ts";
import { testit as chapterNav } from "./chapter-nav.ts";
import { testit as mouseButtonShortcuts } from "./mouse-button-shortcuts.ts";
import { testit as issue6572 } from "./issue-6572.ts";
import { testit as issue6575 } from "./issue-6575.ts";
import { testit as printPreferredPrinter } from "./print-preferred-printer.ts";
import { testit as printDialogMultiFile } from "./print-dialog-multi-file.ts";
import { testit as issue6259 } from "./issue-6259.ts";
import { testit as fullscreenSessionRestore } from "./fullscreen-session-restore.ts";
import { testit as stampEditToolbarName } from "./stamp-edit-toolbar-name.ts";
import { testit as homeTipDoubleClick } from "./home-tip-double-click.ts";
import { testit as issue6261 } from "./issue-6261.ts";
import { testit as commandPaletteAnnotations } from "./command-palette-annotations.ts";
import { testit as paletteDeleteAnnotation } from "./palette-delete-annotation.ts";
import { testit as paletteCommandAvailability } from "./palette-command-availability.ts";
import { testit as recentFilesMenu } from "./recent-files-menu.ts";
import { testit as contextMenuParity } from "./context-menu-parity.ts";
import { testit as debugShowNotif } from "./debug-show-notif.ts";
import { testit as mainMenuParity } from "./main-menu-parity.ts";
import { testit as menuRebuildBurst } from "./menu-rebuild-burst.ts";
import { testit as commandPaletteRowsBuilt } from "./command-palette-rows-built.ts";
import { testit as tabWidthMeasure } from "./tab-width-measure.ts";
import { testit as tocLayoutCache } from "./toc-layout-cache.ts";
import { testit as tabTooltipSize } from "./tab-tooltip-size.ts";
import { testit as endSessionSaves } from "./end-session-saves.ts";
import { testit as quicklookForward } from "./quicklook-forward.ts";
import { testit as ddeGetMousePos } from "./dde-get-mouse-pos.ts";
import { testit as ddeNotify } from "./dde-notify.ts";
import { testit as copyRectSelectionImage } from "./copy-rect-selection-image.ts";
import { testit as staleCacheCleanup } from "./stale-cache-cleanup.ts";
import { testit as browserDocTheme } from "./browser-doc-theme.ts";
import { testit as useTabsTransition } from "./use-tabs-transition.ts";
import { testit as commandPaletteSettings } from "./command-palette-settings.ts";
import { testit as settingsRestoreDefault } from "./settings-restore-default.ts";
import { testit as palettePrefixKeys } from "./palette-prefix-keys.ts";
import { testit as issue6287 } from "./issue-6287.ts";
import { testit as issue6340 } from "./issue-6340.ts";
import { testit as issue6341 } from "./issue-6341.ts";
import { testit as issue6337 } from "./issue-6337.ts";
import { testit as issue6367 } from "./issue-6367.ts";
import { testit as issue6373 } from "./issue-6373.ts";
import { testit as findFloatSwitchResults } from "./find-float-switch-results.ts";
import { testit as signCertify } from "./sign-certify.ts";
import { testit as commandPaletteTheme } from "./command-palette-theme.ts";
import { testit as commandPaletteDeleteTab } from "./command-palette-delete-tab.ts";
import { testit as issue6104 } from "./issue-6104.ts";
import { testit as issue6106 } from "./issue-6106.ts";
import { testit as issue6107 } from "./issue-6107.ts";

import { testit as issue5978 } from "./issue-5978.ts";
import { testit as issue6455 } from "./issue-6455.ts";
import { testit as issue6459 } from "./issue-6459.ts";
import { testit as issue6467 } from "./issue-6467.ts";
import { testit as issue6464 } from "./issue-6464.ts";
import { testit as issue6502 } from "./issue-6502.ts";
import { testit as issue6503 } from "./issue-6503.ts";
import { testit as issue6352 } from "./issue-6352.ts";
import { testit as issue6354 } from "./issue-6354.ts";
import { testit as issue6355 } from "./issue-6355.ts";
import { testit as issue2423 } from "./issue-2423.ts";
import { testit as uiaDocumentText } from "./uia-document-text.ts";
import { testit as issue6167 } from "./issue-6167.ts";
import { testit as issue6168 } from "./issue-6168.ts";
import { testit as issue5918 } from "./issue-5918.ts";
import { testit as issue6101 } from "./issue-6101.ts";
import { testit as issue5963 } from "./issue-5963.ts";
import { testit as issue5964 } from "./issue-5964.ts";
import { testit as issue5965 } from "./issue-5965.ts";
import { testit as issue1315 } from "./issue-1315.ts";
import { testit as issue5581 } from "./issue-5581.ts";
import { testit as issue5991 } from "./issue-5991.ts";
import { testit as issue6422 } from "./issue-6422.ts";
import { testit as issue6127 } from "./issue-6127.ts";
import { testit as issue6163 } from "./issue-6163.ts";
import { testit as issue6166 } from "./issue-6166.ts";
import { testit as issue6169 } from "./issue-6169.ts";
import { testit as issue5771 } from "./issue-5771.ts";
import { testit as issue5980 } from "./issue-5980.ts";
import { testit as issue5982 } from "./issue-5982.ts";
import { testit as issue6035 } from "./issue-6035.ts";
import { testit as issue5984 } from "./issue-5984.ts";
import { testit as issue5979 } from "./issue-5979.ts";
import { testit as findBarDpi } from "./find-bar-dpi.ts";
import { testit as issue6032 } from "./issue-6032.ts";
import { testit as issue5988 } from "./issue-5988.ts";
import { testit as issue5989 } from "./issue-5989.ts";
import { testit as issue5995 } from "./issue-5995.ts";
import { testit as issue5997 } from "./issue-5997.ts";

import { testit as issue6001 } from "./issue-6001.ts";
import { testit as issue5512 } from "./issue-5512.ts";
import { testit as issue6005 } from "./issue-6005.ts";
import { testit as issue4655 } from "./issue-4655.ts";
import { testit as issue6399 } from "./issue-6399.ts";
import { testit as issue6405 } from "./issue-6405.ts";
import { testit as issue6406 } from "./issue-6406.ts";
import { testit as issue6411 } from "./issue-6411.ts";
import { testit as issue6412 } from "./issue-6412.ts";
import { testit as issue6420 } from "./issue-6420.ts";
import { testit as issue6424 } from "./issue-6424.ts";
import { testit as issue6328 } from "./issue-6328.ts";
import { testit as issue5819 } from "./issue-5819.ts";
import { testit as issue4662 } from "./issue-4662.ts";
import { testit as issue6013 } from "./issue-6013.ts";
import { testit as issue6018 } from "./issue-6018.ts";
import { testit as selectionToolbarStays } from "./selection-toolbar-stays.ts";
import { testit as keyboardSelectYankEmpty } from "./keyboard-select-yank-empty.ts";
import { testit as selectionToolbarMove } from "./selection-toolbar-move.ts";
import { testit as selectionFontBbox } from "./selection-font-bbox.ts";
import { testit as issue4839 } from "./issue-4839.ts";
import { testit as issue6023 } from "./issue-6023.ts";
import { testit as issue6017 } from "./issue-6017.ts";
import { testit as issue6025 } from "./issue-6025.ts";
import { testit as issue5946 } from "./issue-5946.ts";
import { testit as issue6012 } from "./issue-6012.ts";
import { testit as issue6581 } from "./issue-6581.ts";
import { testit as issue6694 } from "./issue-6694.ts";
import { testit as issue6080 } from "./issue-6080.ts";
import { testit as issue6203 } from "./issue-6203.ts";
import { testit as issue6205 } from "./issue-6205.ts";
import { testit as advSettingsEnter } from "./adv-settings-enter.ts";
import { testit as comClassObject } from "./com-class-object.ts";
import { testit as thumbnailExeLock } from "./thumbnail-exe-lock.ts";
import { testit as epubThumbnailRepeat } from "./epub-thumbnail-repeat.ts";
import { testit as previewDllUnload } from "./preview-dll-unload.ts";
import { testit as quitDuringSaveSelectionImage } from "./quit-during-save-selection-image.ts";
import { testit as quitDuringThumbnailBatch } from "./quit-during-thumbnail-batch.ts";
import { testit as ngManual } from "./ng-manual.ts";
import { testit as ngMarkdownView } from "./ng-markdown-view.ts";
import { testit as aichatSessions } from "./aichat-sessions.ts";
import { testit as trackpadDiagonalScroll } from "./trackpad-diagonal-scroll.ts";
import { testit as wheelLines } from "./wheel-lines.ts";
import { testit as trackpadPinchZoom } from "./trackpad-pinch-zoom.ts";
import { testit as hexView } from "./hex-view.ts";
import { testit as codexProvider } from "./codex-provider.ts";
import { testit as agyProvider } from "./agy-provider.ts";
import { testit as enforcedSettings } from "./enforced-settings.ts";
import { testit as advSettingsFreshDefaults } from "./adv-settings-fresh-defaults.ts";
import { testit as issue6773 } from "./issue-6773.ts";
import { testit as issue6782 } from "./issue-6782.ts";
import { testit as issue6785 } from "./issue-6785.ts";
import { testit as issue6789 } from "./issue-6789.ts";
import { testit as issue6795 } from "./issue-6795.ts";
import { testit as issue6797 } from "./issue-6797.ts";
import { testit as issue6800 } from "./issue-6800.ts";
import { testit as issue6801 } from "./issue-6801.ts";
import { testit as issue6137AdvSettings } from "./issue-6137-adv-settings.ts";
import { testit as advSettingsHomeReload } from "./adv-settings-home-reload.ts";
import { testit as advSettingsExternalReload } from "./adv-settings-external-reload.ts";
import { testit as reloadSettingsMemoryTrim } from "./reload-settings-memory-trim.ts";
import { testit as commandPaletteExternalReload } from "./command-palette-external-reload.ts";
import { testit as tocShowOnOpen } from "./toc-show-on-open.ts";
import { testit as tocSelectionVisible } from "./toc-selection-visible.ts";
import { testit as tocTreeSentClick } from "./toc-tree-sent-click.ts";
import { testit as tocFavorites } from "./toc-favorites.ts";
import { testit as issue6132 } from "./issue-6132.ts";
import { testit as issue6133 } from "./issue-6133.ts";
import { testit as issue6135 } from "./issue-6135.ts";
import { testit as issue6137 } from "./issue-6137.ts";
import { testit as issue6140 } from "./issue-6140.ts";
import { testit as issue6142 } from "./issue-6142.ts";
import { testit as issue6419 } from "./issue-6419.ts";
import { testit as issue6448 } from "./issue-6448.ts";
import { testit as issue6143 } from "./issue-6143.ts";
import { testit as issue6144 } from "./issue-6144.ts";
import { testit as toolbarTabSwitchPos } from "./toolbar-tab-switch-pos.ts";
import { testit as facingFitTinyViewport } from "./facing-fit-tiny-viewport.ts";
import { testit as mdMissingFile } from "./ad-hoc-md-missing-file.ts";
import { testit as issue6148 } from "./issue-6148.ts";
import { testit as issue6393 } from "./issue-6393.ts";
import { testit as issue6397 } from "./issue-6397.ts";
import { testit as issue6184 } from "./issue-6184.ts";
import { testit as issue6220 } from "./issue-6220.ts";
import { testit as sessionRestoreTabState } from "./session-restore-tab-state.ts";
import { testit as issue6239 } from "./issue-6239.ts";
import { testit as issue6312 } from "./issue-6312.ts";
import { testit as insertImageReload } from "./insert-image-reload.ts";
import { testit as appdataInvalidDir } from "./appdata-invalid-dir.ts";
import { testit as mergeClosePaint } from "./merge-close-paint.ts";
import { testit as mergeHistory } from "./merge-history.ts";
import { testit as mergeStructParents } from "./merge-struct-parents.ts";
import { testit as reuseInstanceFullscreen } from "./reuse-instance-fullscreen.ts";
import { testit as issue6819 } from "./issue-6819.ts";
import { testit as attachmentOpenExternal } from "./attachment-open-external.ts";
import { testit as cbrNetworkUnrar } from "./cbr-network-unrar.ts";
import { testit as fileLinkNoDest } from "./file-link-no-dest.ts";
import { testit as annotTextPopupReload } from "./annot-text-popup-reload.ts";
import { testit as controlPipeBusy } from "./control-pipe-busy.ts";
import { testit as touchLongPressSelect } from "./touch-long-press-select.ts";
import { testit as penInput } from "./pen-input.ts";
import { testit as ebookSettingsOkTab } from "./ebook-settings-ok-tab.ts";
import { testit as issue4210 } from "./issue-4210.ts";
import { testit as annotContentsTabSwitch } from "./annot-contents-tab-switch.ts";
import { testit as signPlacementTabSwitch } from "./sign-placement-tab-switch.ts";
import { testit as changeThemeClosedWindow } from "./change-theme-closed-window.ts";
import { testit as annotAttachFileReload } from "./annot-attach-file-reload.ts";
import { testit as commandPaletteHistoryReload } from "./command-palette-history-reload.ts";
import { testit as commandPaletteSettingReload } from "./command-palette-setting-reload.ts";
import { testit as embeddedHostKilled } from "./embedded-host-killed.ts";
import { testit as commandPaletteTocReload } from "./command-palette-toc-reload.ts";
import { testit as editFavoritesReload } from "./edit-favorites-reload.ts";
import { testit as annotResizeEscape } from "./annot-resize-escape.ts";
import { testit as ctxMenuScroll } from "./ctx-menu-scroll.ts";

import { testit as issue6587 } from "./issue-6587.ts";
import { testit as issue6588 } from "./issue-6588.ts";
import { testit as issue6593 } from "./issue-6593.ts";
import { testit as issue6596 } from "./issue-6596.ts";
import { testit as issue6597 } from "./issue-6597.ts";
import { testit as issue6602 } from "./issue-6602.ts";
import { testit as issue6608 } from "./issue-6608.ts";
import { testit as issue6609 } from "./issue-6609.ts";
import { testit as issue6610 } from "./issue-6610.ts";
import { testit as issue6603 } from "./issue-6603.ts";

async function annotationClipboardTests(): Promise<void> {
  beginSharedControlledSession();
  try {
    await annotUndoRedo();
    await annotUndoOneStep();
    await annotCopyPaste();
    await annotCutPaste();
  } finally {
    await endSharedControlledSession();
  }
}

const parallelScripts = new Map<string, string>();

// Console tests and engine probes that do not automate the desktop.
function parallelTest(name: string): NamedTest {
  const script = `./${name}.ts`;
  parallelScripts.set(name, script);
  return [name, async () => (await import(script)).testit()];
}

export const tests: NamedTest[] = orderForReuse([
  // first: it drives the home page, whose thumbnail selection follows the
  // mouse, so it is the one test that cares what the machine was doing before
  ["issue-5978", issue5978],
  ["issue-6645", issue6645],
  ["issue-6663", issue6663],
  ["issue-6660", issue6660],
  ["issue-6656", issue6656],
  ["issue-6658", issue6658],
  ["issue-6651", issue6651],
  ["issue-6650", issue6650],
  ["issue-6647", issue6647],
  ["issue-6644", issue6644],
  ["issue-4305", issue4305],
  ["issue-6677", issue6677],
  ["issue-6678", issue6678],
  ["issue-6683", issue6683],
  ["issue-6684", issue6684],
  ["issue-6687", issue6687],
  ["toc-expand-chapter", tocExpandChapter],
  ["issue-6431", issue6431],
  ["issue-6581", issue6581],
  ["issue-6694", issue6694],
  ["annot-list-expanded", annotListExpanded],
  ["issue-6133", issue6133],
  parallelTest("build-cli"),
  ["issue-6640", issue6640],
  ["issue-6636", issue6636],
  ["issue-6144", issue6144],
  ["issue-6635", issue6635],
  ["issue-6633", issue6633],
  ["issue-6689", issue6689],
  ["issue-6632", issue6632],
  ["issue-6631", issue6631],
  ["issue-6639", issue6639],
  ["issue-6653", issue6653],
  ["issue-6630", issue6630],
  ["refhover-lineno", refhoverLineno],
  ["refhover-footnote", refhoverFootnote],
  ["issue-6655", issue6655],
  ["refhover-column", refhoverColumn],
  ["refhover-flushleft", refhoverFlushleft],
  ["issue-6624", issue6624],
  parallelTest("issue-6625"),
  ["issue-6623", issue6623],
  ["issue-6620", issue6620],
  ["issue-6619", issue6619],
  ["issue-6355", issue6355],
  ["issue-3489", issue3489],
  ["issue-4839", issue4839],
  ["issue-6610", issue6610],
  ["issue-6609", issue6609],
  ["issue-6608", issue6608],
  ["issue-6259", issue6259],
  ["issue-6654", issue6654],
  ["background-tab-reload", backgroundTabReload],
  ["auto-reload-background", autoReloadBackground],
  ["open-slow-drive", openSlowDrive],
  ["issue-6604", issue6604],
  ["free-text-in-place-edit", freeTextInPlaceEdit],
  ["free-text-rotated-view", freeTextRotatedView],
  ["issue-6551", issue6551],
  ["issue-6603", issue6603],
  ["issue-6602", issue6602],
  ["issue-6596", issue6596],
  ["issue-6597", issue6597],
  ["issue-6593", issue6593],
  ["annotation clipboard tests", annotationClipboardTests],
  ["issue-6232-path-edit", issue6232PathEdit],
  ["issue-6261", issue6261],
  ["issue-3472", issue3472],
  ["read-aloud-lazy-voices", readAloudLazyVoices],
  ["issue-6045", issue6045],
  ["installer-desktop-shortcut", installerDesktopShortcut],
  ["issue-6232", issue6232],
  ["text-snippets", textSnippets],
  ["close-tab-during-placement", closeTabDuringPlacement],
  ["migrate-tab-during-placement", migrateTabDuringPlacement],
  ["close-tab-during-content-edit", closeTabDuringContentEdit],
  ["switch-tab-during-content-edit", switchTabDuringContentEdit],
  ["app-unit-tests", appUnitTests],
  ["cli-automation", cliAutomation],
  parallelTest("jbig2-resize-overflow"),
  // Start the CLI tests with the most work before shorter worker jobs.
  parallelTest("cli-pdf-tools"),
  parallelTest("cli-layout"),
  parallelTest("cli-markdown-cases"),
  parallelTest("cli-stamp"),
  parallelTest("cli-read"),
  parallelTest("cli-markdown-docs"),
  ["issue-6359", issue6359],
  ["touch-long-press-select", touchLongPressSelect],
  ["pen-input", penInput],
  ["tab-selection", tabSelection],
  ["tab-drag-to-window", tabDragToWindow],
  ["issue-6270", issue6270],
  ["issue-5938", issue5938],
  parallelTest("lint-posted-tasks"),
  ["auto-scroll-extras", autoScrollExtras],
  ["custom-zoom-dialog", customZoomDialog],
  ["sumatrapdf-web-dialog", sumatrapdfWebDialog],
  ["sumatrapdf-web-home", sumatrapdfWebHome],
  ["server-sync-hash", serverSyncHash],
  ["server-sync-match", serverSyncMatch],
  ["server-sync-cache", serverSyncCache],
  ["images-to-pdf", imagesToPdf],
  ["export-annotations", exportAnnotations],
  ["locate-file", locateFile],
  ["ctx-menu-pick", ctxMenuPick],
  parallelTest("cli-images"),
  ["issue-1139", issue1139],
  ["issue-6113", issue6113],
  ["sidebar-thumbnails", sidebarThumbnails],
  ["issue-6412", issue6412],
  ["issue-4788", issue4788],
  ["brightness-second-window", brightnessSecondWindow],
  ["ng-dialog-second-window", ngDialogSecondWindow],
  ["ng-dialog-keys-other-window", ngDialogKeysOtherWindow],
  ["issue-5736", issue5736],
  ["codex-provider", codexProvider],
  ["agy-provider", agyProvider],
  ["issue-6405", issue6405],
  ["issue-6236", issue6236],
  ["issue-6169", issue6169],
  ["issue-6055", issue6055],
  ["issue-6323", issue6323],
  ["pdf-only-menu-items", pdfOnlyMenuItems],
  ["session-restore-search", sessionRestoreSearch],
  ["issue-6419", issue6419],
  ["issue-1909", issue1909],
  ["issue-6474", issue6474],
  ["issue-6476", issue6476],
  ["issue-6803", issue6803],
  ["vertical-tabs", verticalTabs],
  ["pdf-size", pdfSize],
  ["pdf-edit-tools", pdfEditTools],
  ["issue-6477", issue6477],
  ["password-dialog-reuse-instance", passwordDialogReuseInstance],
  ["issue-6269", issue6269],
  ["issue-6385", issue6385],
  ["issue-6240", issue6240],
  ["issue-6373", issue6373],
  ["issue-6468", issue6468],
  ["issue-6230", issue6230],
  ["issue-6360", issue6360],
  ["issue-5819", issue5819],
  ["citation-hover-size", citationHoverSize],
  ["issue-6252", issue6252],
  ["ng-embedded", ngEmbedded],
  ["issue-5924", issue5924],
  ["issue-6388", issue6388],
  ["pdf-script", pdfScript],
  ["issue-6352", issue6352],
  ["issue-6354", issue6354],
  ["line-annotation-placement", lineAnnotationPlacement],
  ["polyline-annotation-placement", polylineAnnotationPlacement],
  ["shape-annotation-placement", shapeAnnotationPlacement],
  ["epub-restyle-fit-content", epubRestyleFitContent],
  ["annot-text-popup-reload", annotTextPopupReload],
  ["read-aloud-lazy-chapters", readAloudLazyChapters],
  ["read-aloud-epub-narration", readAloudEpubNarration],
  ["selection-toolbar-move", selectionToolbarMove],
  ["issue-6070", issue6070],
  ["issue-6372", issue6372],
  ["issue-5890", issue5890],
  ["issue-6429", issue6429],
  ["issue-6433", issue6433],
  ["ai-chat-math", aiChatMath],
  ["issue-6614", issue6614],
  ["redact-actualtext", redactActualText],
  ["txt-encoding", txtEncoding],
  ["html-toc-targets", htmlTocTargets],
  ["pdf-dest-rotated", pdfDestRotated],
  ["pdf-sign-widget-error", pdfSignWidgetError],
  ["svg-image-subarea", svgImageSubarea],
  ["pdf-password-field", pdfPasswordField],
  ["pdf-combo-display", pdfComboDisplay],
  ["html-relative-images", htmlRelativeImages],
  ["pdf-ttc-font-faces", pdfTtcFontFaces],
  ["pdf-tounicode-surrogates", pdfTounicodeSurrogates],
  ["txt-chapters-toc", txtChaptersToc],
  ["comicinfo-xml", comicInfoXml],
  ["pdf-abandon-font-cache", pdfAbandonFontCache],
  ["pdf-form-reset-appearance", pdfFormResetAppearance],
  ["pdf-script-radio-value", pdfScriptRadioValue],
  ["md-heading-anchors", mdHeadingAnchors],
  ["pdf-field-mixed-scripts", pdfFieldMixedScripts],
  ["svg-image-aspect", svgImageAspect],
  ["svg-content-sniff", svgContentSniff],
  parallelTest("issue-6434"),
  ["issue-6407", issue6407],
  ["issue-6435", issue6435],
  ["issue-6437", issue6437],
  ["issue-6439", issue6439],
  ["convert-epub-to-pdf", convertEpubToPdf],
  ["rtf", rtf],
  ["issue-6239", issue6239],
  ["issue-3755", issue3755],
  ["precision-touchpad-scroll", precisionTouchpadScroll],
  parallelTest("pdf-save-dedup-stream"),
  parallelTest("pdf-xref-misnumbered"),
  parallelTest("aichat-text-dir"),
  parallelTest("issue-5446"),
  ["annot-color-dropdown", annotColorDropdown],
  ["free-text-edit-toolbar", freeTextEditToolbar],
  ["annot-revision-cloud", annotRevisionCloud],
  ["edit-menu", editMenu],
  ["ink-shape-snap", inkShapeSnap],
  ["fit-content-white-fill", fitContentWhiteFill],
  ["open-another-copy", openAnotherCopy],
  ["night-light", nightLight],
  ["touch-tab-tooltip", touchTabTooltip],
  ["free-text-edit-zoom", freeTextEditZoom],
  ["pdf-edit-toolbar-interaction", pdfEditToolbarInteraction],
  ["sidebar-thumbnails-wheel", sidebarThumbnailsWheel],
  ["issue-6305", issue6305],
  ["issue-6312", issue6312],
  ["palette-prefix-keys", palettePrefixKeys],
  ["sign-certify", signCertify],
  ["issue-6271", issue6271],
  ["form-js-no-stderr", formJsNoStderr],
  ["issue-4291", issue4291],
  ["issue-6279", issue6279],
  ["issue-2423", issue2423],
  ["uia-document-text", uiaDocumentText],
  parallelTest("jpeg-xl-pdf"),
  ["issue-6276", issue6276],
  ["sumatrapdf-tool-proxy", sumatrapdfToolProxy],
  parallelTest("issue-6402"),
  ["toolbar-hover-dropdown", toolbarHoverDropdown],
  ["session-restore-tab-state", sessionRestoreTabState],
  ["exit-edit-pdf-deselects", exitEditPdfDeselects],
  ["issue-5933", issue5933],
  ["issue-6117", issue6117],
  ["issue-2799", issue2799],
  ["ink-thickness", inkThickness],
  ["ink-annotation-placement", inkAnnotationPlacement],
  ["ink-grouping", inkGrouping],
  ["ink-eraser", inkEraser],
  ["pen-draw-gestures", penDrawGestures],
  ["insert-blank-page", insertBlankPage],
  ["rotate-pdf-page", rotatePdfPage],
  ["insert-pdf-pages", insertPdfPages],
  ["toolbar-zoom-text", toolbarZoomText],
  ["pdf-bookmark-indent", pdfBookmarkIndent],
  ["issue-6832", issue6832],
  ["laser-trail", laserTrail],
  ["pdf-script-events", pdfScriptEvents],
  ["ctrl-tab-resize", ctrlTabResize],
  ["epub-heading-toc", epubHeadingToc],
  ["annot-moveable-types", annotMoveableTypes],
  ["move-polygon-polyline-ink", movePolygonPolylineInk],
  ["issue-5918", issue5918],
  ["issue-6167", issue6167],
  ["issue-6168", issue6168],
  ["ctx-menu-reload", ctxMenuReload],
  ["tab-ctx-menu-close", tabCtxMenuClose],
  ["home-two-windows", homeTwoWindows],
  ["issue-5870", issue5870],
  ["issue-6199", issue6199],
  ["issue-6216", issue6216],
  ["comic-fit-page-relayout", comicFitPageRelayout],
  ["issue-6225", issue6225],
  parallelTest("issue-6229"),
  parallelTest("issue-6245"),
  ["issue-6244", issue6244],
  ["issue-6246", issue6246],
  ["issue-6247", issue6247],
  ["issue-6250", issue6250],
  parallelTest("issue-5803"),
  ["issue-3862", issue3862],
  ["issue-6248", issue6248],
  ["office-viewing", officeViewing],
  ["docx-rendering", docxRendering],
  ["issue-6256", issue6256],
  ["annot-nudge", annotNudge],
  ["sign-with-image", signWithImage],
  ["always-show-sidebar", alwaysShowSidebar],
  ["issue-6184", issue6184],
  ["image-only-palette-items", imageOnlyPaletteItems],
  ["issue-6151", issue6151],
  ["issue-6161", issue6161],
  ["issue-6140", issue6140],
  ["ad-hoc-md-missing-file", mdMissingFile],
  ["issue-6142", issue6142],
  ["issue-6448", issue6448],
  ["issue-6148", issue6148],
  ["issue-6393", issue6393],
  ["issue-6397", issue6397],
  ["issue-6143", issue6143],
  ["issue-5993", issue5993],
  ["issue-2629", issue2629],
  ["issue-6135", issue6135],
  ["issue-4276", issue4276],
  ["embedded-image-attachment", embeddedImageAttachment],
  parallelTest("murun-embedded-files"),
  parallelTest("murun-get-array-index"),
  ["drag-out-attachment-tab", dragOutAttachmentTab],
  ["tts-engine-crash-recovery", ttsEngineCrashRecovery],
  ["read-aloud-close-during-speak", readAloudCloseDuringSpeak],
  ["read-aloud-restyle-stale-page", readAloudRestyleStalePage],
  ["lazy-tab-state-after-save", lazyTabStateAfterSave],
  ["session-kept-by-settings-migration", sessionKeptBySettingsMigration],
  ["session-restore-empty-window", sessionRestoreEmptyWindow],
  ["lazy-tab-select-paint", lazyTabSelectPaint],
  ["lazy-tab-saved-page", lazyTabSavedPage],
  ["settings-truncated-backup", settingsTruncatedBackup],
  ["pending-tab-freed-session-state", pendingTabFreedSessionState],
  ["form-js-throw", formJsThrow],
  ["toggle-zoom-failed-tab", toggleZoomFailedTab],
  ["restore-chm-missing-tab", restoreChmMissingTab],
  ["restore-session-close-reentry", restoreSessionCloseReentry],
  ["issue-4705", issue4705],
  ["toc-tree-sent-click", tocTreeSentClick],
  ["toc-favorites", tocFavorites],
  ["issue-5956", issue5956],
  ["issue-6137", issue6137],
  ["issue-6387", issue6387],
  ["issue-6103", issue6103],
  ["issue-6062", issue6062],
  ["issue-6101", issue6101],
  ["issue-5907", issue5907],
  ["issue-893", issue893],
  ["find-f4-shortcut", findF4Shortcut],
  ["issue-6706", issue6706],
  ["issue-6715", issue6715],
  ["issue-6721", issue6721],
  ["issue-6722", issue6722],
  ["issue-6723", issue6723],
  ["issue-6725", issue6725],
  ["issue-6733", issue6733],
  ["issue-6735", issue6735],
  ["issue-6736", issue6736],
  ["issue-6737", issue6737],
  ["issue-6738", issue6738],
  ["issue-6790", issue6790],
  ["find-history-alt-down", findHistoryAltDown],
  parallelTest("cmyk-image-save"),
  parallelTest("issue-6214"),
  parallelTest("issue-5868"),
  ["issue-2252", issue2252],
  parallelTest("issue-5944"),
  ["issue-6039", issue6039],
  ["issue-4398", issue4398],
  ["issue-6346", issue6346],
  parallelTest("issue-6348"),
  ["issue-750", issue750],
  ["issue-5964", issue5964],
  ["issue-6013", issue6013],
  ["issue-5989", issue5989],

  // --- no Sumatra process -------------------------------------------------
  parallelTest("lint-command-ids"),
  parallelTest("lint-control-ids"),
  parallelTest("lint-repo-rules"),
  parallelTest("font-map-current"),
  parallelTest("combining-mark-first"),
  ["issue-5844", issue5844],
  parallelTest("issue-3434"),
  ["issue-1809", issue1809],
  parallelTest("issue-5875"),

  // --- default session: -for-testing + quadrant window + -dbg-control ----
  ["issue-6037", issue6037],
  ["issue-6043", issue6043],
  ["issue-6046", issue6046],
  ["issue-6048", issue6048],
  ["issue-6054", issue6054],
  ["text-annotation-placement", textAnnotationPlacement],
  ["free-text-annotation-placement", freeTextAnnotationPlacement],
  ["issue-6198", issue6198],
  ["create-annot-enters-edit-mode", createAnnotEntersEditMode],
  ["issue-6166", issue6166],
  ["issue-5771", issue5771],
  ["issue-6111", issue6111],
  ["annot-list-placement", annotListPlacement],
  ["issue-6675", issue6675],
  ["duplicate-tab-position", duplicateTabPosition],
  ["duplicate-tab-view", duplicateTabView],
  ["thumbnail-cache-dir", thumbnailCacheDir],
  ["thumbnail-last-read", thumbnailLastRead],
  ["reuse-instance-settings-flags", reuseInstanceSettingsFlags],
  ["toolbar-tooltip-deactivate", toolbarTooltipDeactivate],
  ["settings-upgrade", settingsUpgrade],
  ["home-sort-by-closed", homeSortByClosed],
  ["clear-history-favorites", clearHistoryFavorites],
  ["synctex-page-break", synctexPageBreak],
  ["discussion-3446-fitr", discussion3446Fitr],
  ["discussion-3446-eplan", discussion3446Eplan],
  ["shortcuts-reload", shortcutsReload],
  ["shortcut-tab", shortcutTab],
  ["shortcut-in-find-box", shortcutInFindBox],
  ["stamp-caret-annotation-placement", stampCaretAnnotationPlacement],
  ["issue-6112", issue6112],
  ["redact-annotations", redactAnnotations],
  ["issue-1315", issue1315],
  ["issue-5581", issue5581],
  ["issue-5991", issue5991],
  ["issue-6422", issue6422],
  ["issue-6127", issue6127],
  ["issue-6163", issue6163],
  ["issue-4973", issue4973],
  parallelTest("issue-2083"),
  ["issue-6241", issue6241],
  parallelTest("issue-5329"),
  ["issue-6288", issue6288],
  ["issue-5718", issue5718],
  ["issue-5734", issue5734],
  ["issue-5529", issue5529],
  ["issue-4684", issue4684],
  ["issue-6302", issue6302],
  ["issue-5922", issue5922],
  ["issue-5926", issue5926],
  ["issue-1914", issue1914],
  parallelTest("issue-1198"),
  parallelTest("issue-2568"),
  ["issue-6190", issue6190],
  ["issue-6201", issue6201],
  ["issue-6194", issue6194],
  ["ink-annotation-bounds", inkAnnotationBounds],
  ["issue-6197", issue6197],
  ["find-wildcards", findWildcards],
  ["issue-find-match-select", findMatchSelect],
  ["issue-2810", splitView],
  ["compare-pdf", comparePdf],
  ["find-in-files", findInFiles],
  ["find-results-sorted", findResultsSorted],
  ["find-scrollbar-markers", findScrollbarMarkers],
  ["find-window-layout", findWindowLayout],
  ["find-ui-state", findUiState],
  ["goto-page-word-after-find", gotoPageWordAfterFind],
  ["issue-5874", issue5874],
  ["issue-5869", issue5869],
  ["issue-5881", issue5881],
  ["rect-selection-drag", rectSelectionDrag],
  ["issue-1085", issue1085],
  ["issue-2873", issue2873],
  ["issue-5937", issue5937],
  parallelTest("issue-933"),
  parallelTest("issue-3219"),
  parallelTest("issue-5404"),
  ["issue-5407", issue5407],
  parallelTest("issue-5537"),
  parallelTest("issue-5597"),
  parallelTest("issue-5642"),
  parallelTest("issue-5665"),
  parallelTest("issue-5677"),
  parallelTest("issue-5681"),
  parallelTest("issue-1724"),
  parallelTest("issue-2239"),
  ["issue-1744", issue1744],
  parallelTest("issue-3415"),
  parallelTest("issue-1201"),
  parallelTest("issue-5724"),
  ["issue-6227", issue6227],
  parallelTest("issue-1189"),
  parallelTest("issue-5871"),
  parallelTest("issue-5873"),
  ["security-ghsa-jf4v-rw66-j4w2", ghsaJf4vRw66J4w2],
  parallelTest("issue-5317"),
  parallelTest("issue-5694"),
  ["issue-1699", issue1699],
  ["issue-3585", issue3585],
  parallelTest("issue-2155"),
  ["issue-2254", issue2254],
  ["issue-1846", issue1846],
  ["xmp-properties", xmpProperties],
  ["epub-metadata-properties", epubMetadataProperties],
  ["issue-5950", issue5950],
  ["pdf-tools-encrypted", pdfToolsEncrypted],
  ["pdf-tools-unsaved-annots", pdfToolsUnsavedAnnots],
  ["pdf-remove-permissions", pdfRemovePermissions],
  ["toc-locate-filtered", tocLocateFiltered],
  ["pdf-decrypt-remembered-key", pdfDecryptRememberedKey],
  ["security-ghsa-p2ph-2rvm-q37m", ghsaP2ph2rvmQ37m],
  ["security-ghsa-5wm7-225j-9qcj", ghsa5wm7225j9qcj],
  ["security-ghsa-3w4j-f76f-p29f", ghsa3w4jf76fp29f],
  parallelTest("issue-6364"),
  ["issue-6365", issue6365],
  ["issue-6378", issue6378],
  ["issue-6379", issue6379],
  ["issue-6380", issue6380],
  ["markdown-path-traversal", markdownPathTraversal],
  ["issue-5780", issue5780],
  ["issue-5845", issue5845],
  ["issue-5963", issue5963],
  ["issue-5965", issue5965],

  // --- isolated session: -appdata, saveSettings, or own window placement -
  ["favorites-menu", favoritesMenu],
  ["edit-favorites", editFavorites],
  ["file-menu-send-by-email", fileMenuSendByEmail],
  ["favorites-tab-after-document-close", favoritesTabAfterDocumentClose],
  ["issue-3744", issue3744],
  ["issue-4986", issue4986],
  ["issue-5095", issue5095],
  ["customize-toolbar", customizeToolbar],
  ["custom-stamps", customStamps],
  ["add-comment", addComment],
  ["comment-hover", commentHover],
  ["comment-hover-citation", commentHoverCitation],
  ["comment-editor-scrollbar", commentEditorScrollbar],
  ["annot-mark-lines", annotMarkLines],
  ["issue-3731", issue3731],
  ["issue-5751", issue5751],
  ["issue-4753", issue4753],
  ["issue-4055", issue4055],
  ["issue-2165", issue2165],
  ["issue-2258", issue2258],
  ["issue-2737", issue2737],
  ["issue-6030", issue6030],
  ["issue-6050", issue6050],
  ["issue-6265", issue6265],
  ["issue-6266", issue6266],
  parallelTest("issue-6330"),
  parallelTest("issue-6332"),
  parallelTest("issue-6339"),
  parallelTest("issue-1293"),
  parallelTest("epub-first-page-image"),
  parallelTest("css-invalid-color"),
  parallelTest("css-rgba-import"),
  parallelTest("pdf-empty-cropbox"),
  parallelTest("epub-pre-wraps"),
  ["issue-6361", issue6361],
  ["cad-blacklisted-producer", cadBlacklistedProducer],
  ["issue-6362", issue6362],
  ["issue-6280", issue6280],
  parallelTest("issue-6322"),
  parallelTest("issue-6324"),
  ["issue-5911", issue5911],
  ["issue-6088", issue6088],
  ["issue-6137-contents", issue6137Contents],
  ["issue-6093", issue6093],
  ["issue-6095", issue6095],
  ["epub-theme-restyle", epubThemeRestyle],
  ["show-chapters-in-ebooks", showChaptersInEbooks],
  ["epub-relayout-stale-page", epubRelayoutStalePage],
  ["epub-quit-during-layout", epubQuitDuringLayout],
  parallelTest("issue-5943"),
  ["issue-6118", issue6118],
  ["issue-6120", issue6120],
  ["issue-6123", issue6123],
  ["annot-filter-syntax", annotFilterSyntax],
  ["annot-next-prev", annotNextPrev],
  ["type-page-number", typePageNumber],
  ["fit-width-no-hscroll", fitWidthNoHScroll],
  ["annot-note-splitter", annotNoteSplitter],
  ["annot-filter-close-tab", annotFilterCloseTab],
  ["annot-filter-close-window", annotFilterCloseWindow],
  ["annot-filter-save", annotFilterSave],
  ["external-change-after-save", externalChangeAfterSave],
  ["issue-6136", issue6136],
  parallelTest("issue-1930"),
  ["issue-1106", issue1106],
  ["issue-814", issue814],
  ["issue-1422", issue1422],
  ["issue-1438", issue1438],
  ["issue-1136", issue1136],
  ["issue-1998", issue1998],
  ["issue-2199", issue2199],
  parallelTest("issue-906"),
  ["issue-3560", issue3560],
  ["issue-3591", issue3591],
  ["issue-4545", issue4545],
  ["issue-4576", issue4576],
  ["issue-5850", issue5850],
  ["issue-6028", issue6028],
  ["issue-6228", issue6228],
  ["issue-6469", issue6469],
  ["issue-6470", issue6470],
  parallelTest("issue-6472"),
  ["issue-6232-filter", issue6232Filter],
  ["issue-6232-refresh", issue6232Refresh],
  ["issue-6234", issue6234],
  ["issue-6414", issue6414],
  ["issue-5817", issue5817],
  ["issue-6238", issue6238],
  ["issue-1841", issue1841],
  ["sidebar-hide-drops-focus", sidebarHideDropsFocus],
  ["hidden-text-field-drops-focus", hiddenTextFieldDropsFocus],
  ["render-selections-8bpp", renderSelections8bpp],
  ["epub-no-unclosed-device", epubNoUnclosedDevice],
  ["issue-6224", issue6224],
  ["issue-5969", issue5969],
  ["issue-5867", issue5867],
  ["issue-5899", issue5899],
  ["settings-persist", settingsPersist],
  ["issue-5970", issue5970],
  ["home-font-size", homeFontSize],
  ["home-metadata", homeMetadata],
  ["paragraph-focus", paragraphFocus],
  ["markdown-archive", markdownArchive],
  ["read-mode-layout", readModeLayout],
  ["read-mode-translation", readModeTranslation],
  ["ai-citations", aiCitations],
  ["epub-folder", epubFolder],
  ["floating-favorites", floatingFavorites],
  ["home-tab-groups", homeTabGroups],
  ["home-pin", homePin],
  ["home-theme-icons", homeThemeIcons],
  ["issue-5971", issue5971],
  ["command-palette-shortcut-filter", commandPaletteShortcutFilter],
  ["command-palette-typing", commandPaletteTyping],
  ["command-palette-alt-names", commandPaletteAltNames],
  ["command-palette-thumbnails", commandPaletteThumbnails],
  ["tab-overview", tabOverview],
  ["wheel-while-closing", wheelWhileClosing],
  ["hwheel-home", hwheelHome],
  ["tab-menu-close", tabMenuClose],
  ["tab-duplicate-no-file", tabDuplicateNoFile],
  ["webview-no-local-app-data", webviewNoLocalAppData],
  ["chapter-nav", chapterNav],
  ["mouse-button-shortcuts", mouseButtonShortcuts],
  parallelTest("issue-6483"),
  parallelTest("issue-6485"),
  parallelTest("issue-6576"),
  ["issue-6572", issue6572],
  ["issue-6575", issue6575],
  parallelTest("issue-6500"),
  parallelTest("font-download"),
  ["vertical-punctuation", verticalPunctuation],
  parallelTest("font-system-substitutes"),
  ["print-preferred-printer", printPreferredPrinter],
  ["print-dialog-multi-file", printDialogMultiFile],
  ["fullscreen-session-restore", fullscreenSessionRestore],
  ["stamp-edit-toolbar-name", stampEditToolbarName],
  ["home-tip-double-click", homeTipDoubleClick],
  ["command-palette-annotations", commandPaletteAnnotations],
  ["palette-delete-annotation", paletteDeleteAnnotation],
  ["palette-command-availability", paletteCommandAvailability],
  ["recent-files-menu", recentFilesMenu],
  ["context-menu-parity", contextMenuParity],
  ["debug-show-notif", debugShowNotif],
  ["main-menu-parity", mainMenuParity],
  ["menu-rebuild-burst", menuRebuildBurst],
  ["command-palette-rows-built", commandPaletteRowsBuilt],
  ["tab-width-measure", tabWidthMeasure],
  ["toc-layout-cache", tocLayoutCache],
  ["tab-tooltip-size", tabTooltipSize],
  ["end-session-saves", endSessionSaves],
  ["quicklook-forward", quicklookForward],
  ["dde-get-mouse-pos", ddeGetMousePos],
  ["dde-notify", ddeNotify],
  ["copy-rect-selection-image", copyRectSelectionImage],
  ["stale-cache-cleanup", staleCacheCleanup],
  ["browser-doc-theme", browserDocTheme],
  ["use-tabs-transition", useTabsTransition],
  ["command-palette-settings", commandPaletteSettings],
  ["settings-restore-default", settingsRestoreDefault],
  ["issue-6287", issue6287],
  ["issue-6340", issue6340],
  ["issue-6341", issue6341],
  ["issue-6337", issue6337],
  ["issue-6367", issue6367],
  ["find-float-switch-results", findFloatSwitchResults],
  ["command-palette-theme", commandPaletteTheme],
  ["command-palette-delete-tab", commandPaletteDeleteTab],
  ["issue-6104", issue6104],
  ["issue-6106", issue6106],
  ["issue-6107", issue6107],
  parallelTest("issue-5968"),
  ["issue-5980", issue5980],
  ["issue-5982", issue5982],
  ["issue-6035", issue6035],
  ["issue-5984", issue5984],
  ["issue-5979", issue5979],
  ["find-bar-dpi", findBarDpi],
  ["issue-6032", issue6032],
  ["issue-5988", issue5988],
  ["issue-5995", issue5995],
  ["issue-5997", issue5997],
  ["issue-6001", issue6001],
  parallelTest("issue-4157"),
  ["issue-5512", issue5512],
  ["issue-6005", issue6005],
  ["issue-4655", issue4655],
  parallelTest("issue-4315"),
  ["issue-6399", issue6399],
  parallelTest("issue-6400"),
  ["issue-6406", issue6406],
  parallelTest("issue-6409"),
  ["issue-6411", issue6411],
  ["issue-6420", issue6420],
  ["issue-6424", issue6424],
  parallelTest("issue-6421"),
  ["issue-6328", issue6328],
  ["issue-4662", issue4662],
  ["issue-6018", issue6018],
  ["selection-toolbar-stays", selectionToolbarStays],
  ["keyboard-select-yank-empty", keyboardSelectYankEmpty],
  ["selection-font-bbox", selectionFontBbox],
  ["issue-6023", issue6023],
  ["issue-6017", issue6017],
  ["issue-6025", issue6025],
  ["issue-5946", issue5946],
  ["issue-6012", issue6012],
  ["issue-6080", issue6080],
  ["issue-6203", issue6203],
  ["issue-6205", issue6205],
  ["adv-settings-enter", advSettingsEnter],
  ["hex-view", hexView],
  ["adv-settings-fresh-defaults", advSettingsFreshDefaults],
  ["enforced-settings", enforcedSettings],
  ["issue-6773", issue6773],
  ["issue-6782", issue6782],
  ["issue-6785", issue6785],
  ["issue-6789", issue6789],
  ["issue-6795", issue6795],
  ["issue-6797", issue6797],
  ["issue-6800", issue6800],
  ["issue-6801", issue6801],
  ["issue-6137-adv-settings", issue6137AdvSettings],
  ["adv-settings-home-reload", advSettingsHomeReload],
  ["adv-settings-external-reload", advSettingsExternalReload],
  ["reload-settings-memory-trim", reloadSettingsMemoryTrim],
  ["command-palette-external-reload", commandPaletteExternalReload],
  parallelTest("toc-title-fallback"),
  ["toc-show-on-open", tocShowOnOpen],
  ["toc-selection-visible", tocSelectionVisible],
  ["com-class-object", comClassObject],
  ["thumbnail-exe-lock", thumbnailExeLock],
  ["epub-thumbnail-repeat", epubThumbnailRepeat],
  ["preview-dll-unload", previewDllUnload],
  ["quit-during-save-selection-image", quitDuringSaveSelectionImage],
  ["quit-during-thumbnail-batch", quitDuringThumbnailBatch],
  ["issue-6132", issue6132],
  ["toolbar-tab-switch-pos", toolbarTabSwitchPos],
  ["facing-fit-tiny-viewport", facingFitTinyViewport],
  ["issue-trim-margins", issueTrimMargins],
  ["trim-empty-margins-restore", trimEmptyMarginsRestore],
  ["trans-dl-retry", transDlRetry],
  ["translation-consistency", translationConsistency],
  ["trim-top-bottom", trimTopBottom],
  ["edit-content", editContent],
  ["trim-dialog", trimDialog],
  ["issue-6220", issue6220],
  parallelTest("tool-poster"),
  parallelTest("tool-merge"),
  parallelTest("tool-grep"),
  parallelTest("tool-convert"),
  ["issue-6745", issue6745],
  ["issue-6747", issue6747],
  ["issue-6748", issue6748],
  ["issue-6749", issue6749],
  ["issue-6752", issue6752],
  ["issue-6809", issue6809],
  ["issue-6812", issue6812],
  ["issue-6823", issue6823],
  ["issue-6824", issue6824],
  ["issue-6826", issue6826],
  ["issue-6827", issue6827],
  ["issue-6836", issue6836],
  ["issue-6828", issue6828],
  ["issue-6754", issue6754],
  ["issue-6757", issue6757],
  ["insert-image-reload", insertImageReload],
  ["appdata-invalid-dir", appdataInvalidDir],
  ["merge-close-paint", mergeClosePaint],
  ["merge-history", mergeHistory],
  ["merge-struct-parents", mergeStructParents],
  ["reuse-instance-fullscreen", reuseInstanceFullscreen],
  ["issue-6819", issue6819],
  ["attachment-open-external", attachmentOpenExternal],
  ["cbr-network-unrar", cbrNetworkUnrar],
  ["file-link-no-dest", fileLinkNoDest],
  ["control-pipe-busy", controlPipeBusy],
  ["issue-6441", issue6441],
  ["issue-6442", issue6442],
  ["issue-6444", issue6444],
  ["epub-image-preview", epubImagePreview],
  ["mouse-mode", mouseMode],
  ["command-names-language", commandNamesLanguage],
  ["issue-6835", issue6835],
  ["toolbar-mode-settings", toolbarModeSettings],
  ["issue-6455", issue6455],
  ["issue-6459", issue6459],
  ["issue-6467", issue6467],
  ["issue-6464", issue6464],
  ["issue-6502", issue6502],
  ["issue-6503", issue6503],
  parallelTest("issue-3271"),
  ["issue-6462", issue6462],
  ["issue-6480", issue6480],
  ["issue-6481", issue6481],
  ["toolbar-wrap", toolbarWrap],
  ["reopen-closed-window", reopenClosedWindow],
  ["tab-group-autosync", tabGroupAutoSync],
  ["tab-groups-close-paint", tabGroupsClosePaint],
  ["translate-dialog-owner", translateDialogOwner],
  ["notif-groups", notifGroups],
  ["dde-reuse-empty-window", ddeReuseEmptyWindow],
  ["tab-group-empty-path", tabGroupEmptyPath],
  ["replace-image", replaceImage],
  ["read-columns", readColumns],
  ["issue-6486", issue6486],
  parallelTest("cli-annotations-render"),
  ["pdf-compress-quality", pdfCompressQuality],
  parallelTest("form-field-fit"),
  ["next-file-at-end", nextFileAtEnd],
  ["notif-over-page-info-bar", notifOverPageInfoBar],
  ["export-markdown", exportMarkdown],
  ["export-office", exportOffice],
  ["read-mode", readMode],
  parallelTest("free-text-valign"),
  parallelTest("cli-annotate"),
  parallelTest("vertical-text-markup"),
  parallelTest("ctrl-double-click-add-word"),
  parallelTest("cli-sign"),
  ["startup-window-shown", startupWindowShown],
  ["no-external-launch", noExternalLaunch],
  ["home-page-mac-delete", homePageMacDelete],
  ["mac-native-fullscreen", macNativeFullscreen],
  ["close-window", closeWindow],
  ["dialog-owner-closed", dialogOwnerClosed],
  ["pdf-stamp-dialog", pdfStampDialog],
  ["pdf-layout-dialog", pdfLayoutDialog],
  ["issue-4184", issue4184],
  ["issue-4184-automatic", issue4184Automatic],
  ["issue-4184-layout", issue4184Layout],
  ["issue-6487", issue6487],
  ["issue-6488", issue6488],
  ["issue-6489", issue6489],
  ["issue-6490", issue6490],
  ["issue-6491", issue6491],
  ["issue-6578", issue6578],
  ["issue-6579", issue6579],
  ["issue-6492", issue6492],
  ["issue-6493", issue6493],
  ["issue-6494", issue6494],
  ["issue-6495", issue6495],
  ["issue-6496", issue6496],
  ["issue-6497", issue6497],
  ["issue-6221", issue6221],
  ["issue-6505", issue6505],
  ["issue-6506", issue6506],
  ["issue-6618", issue6618],
  ["startup-page-after-session", startupPageAfterSession],
  ["copy-join-lines", copyJoinLines],
  ["tab-switch-ends-modes", tabSwitchEndsModes],
  ["scrollbar-capture-loss", scrollbarCaptureLoss],
  ["next-file-save-prompt", nextFileSavePrompt],
  ["save-prompt-fails", savePromptFails],
  ["session-restore-broken-file", sessionRestoreBrokenFile],
  ["slideshow", slideshow],
  ["tab-switch-presentation", tabSwitchPresentation],
  ["reload-keeps-fullscreen-layout", reloadKeepsFullscreenLayout],
  ["fullscreen-display-change", fullscreenDisplayChange],
  ["dpi-display-change", dpiDisplayChange],
  ["presentation-activating-click", presentationActivatingClick],
  ["close-window-with-dialog", closeWindowWithDialog],
  ["close-window-with-frame-dialog", closeWindowWithFrameDialog],
  ["caption-capture-loss", captionCaptureLoss],
  ["menu-bar-armed-deactivate", menuBarArmedDeactivate],
  ["issue-6509", issue6509],
  ["issue-6517", issue6517],
  ["issue-3940", issue3940],
  ["issue-6520", issue6520],
  ["pdf-page-and-bookmark-editing", pdfPageAndBookmarkEditing],
  ["pdf-page-adjustment", pdfPageAdjustment],
  ["pdf-searchable", pdfSearchable],
  ["issue-6522", issue6522],
  ["issue-6537", issue6537],
  ["issue-6539", issue6539],
  ["issue-6541", issue6541],
  ["issue-6540", issue6540],
  ["issue-6570", issue6570],
  ["issue-6542", issue6542],
  ["toggle-state-arg", toggleStateArg],
  ["discussion-6543", discussion6543],
  ["discussion-3023", discussion3023],
  ["issue-6544", issue6544],
  ["issue-6549", issue6549],
  ["issue-6550", issue6550],
  ["issue-6556", issue6556],
  ["issue-6534", issue6534],
  ["issue-6558", issue6558],
  ["issue-6561", issue6561],
  ["issue-6563", issue6563],
  ["issue-6565", issue6565],
  ["issue-6566", issue6566],
  ["issue-6521", issue6521],
  ["issue-6560", issue6560],
  ["issue-6709", issue6709],
  ["issue-6705", issue6705],
  ["issue-6804", issue6804],
  ["issue-6712", issue6712],
  ["issue-6567", issue6567],
  ["issue-6568", issue6568],
  ["issue-5884", issue5884],
  ["f7-ends-placement", f7EndsPlacement],
  ["find-ui-one-at-a-time", findUiOneAtATime],
  ["custom-ai", customAI],
  ["custom-ai-ui", customAIUI],
  ["custom-ai-settings", customAISettings],
  ["custom-ai-translate", customAITranslate],
  ["translate-target-language", translateTargetLanguage],
  ["translate-tooltip", translateTooltip],
  ["ng-manual", ngManual],
  ["ng-markdown-view", ngMarkdownView],
  ["aichat-sessions", aichatSessions],
  ["trackpad-diagonal-scroll", trackpadDiagonalScroll],
  ["wheel-lines", wheelLines],
  ["trackpad-pinch-zoom", trackpadPinchZoom],
  ["toolbar-right-click", toolbarRightClick],
  ["stale-build-dir-future", staleBuildDirFuture],
  ["save-annots-same-path", saveAnnotsSamePath],
  ["ebook-settings-ok-tab", ebookSettingsOkTab],
  ["issue-4210", issue4210],
  ["annot-contents-tab-switch", annotContentsTabSwitch],
  ["sign-placement-tab-switch", signPlacementTabSwitch],
  ["change-theme-closed-window", changeThemeClosedWindow],
  ["annot-attach-file-reload", annotAttachFileReload],
  ["command-palette-history-reload", commandPaletteHistoryReload],
  ["command-palette-setting-reload", commandPaletteSettingReload],
  ["embedded-host-killed", embeddedHostKilled],
  ["command-palette-toc-reload", commandPaletteTocReload],
  ["edit-favorites-reload", editFavoritesReload],
  ["annot-resize-escape", annotResizeEscape],
  ["ctx-menu-scroll", ctxMenuScroll],
  ["issue-6587", issue6587],
  ["issue-6588", issue6588],
]);

export async function testit(opts?: SuiteOptions): Promise<void> {
  const t0 = performance.now();
  const silent = opts?.silent ?? false;
  if (!opts?.keepTestTimes) resetTestTimes();
  startSuiteProgress(tests.length);
  // the right half of the screen: this suite is run by a person, so the window
  // stays out of the way (run-github-ci.ts asks for the whole work area)
  setTestWindowLayout("rightHalf");
  const [first, ...uiTests] = tests.filter(([name]) => !parallelScripts.has(name));
  const serialOpts = { silent, keepTestTimes: true, summary: false };
  await runNamedTests([first!], serialOpts);

  // Some UI tests enumerate or shut down processes by image name.
  await runParallelTests(parallelScripts, silent);
  try {
    await runNamedTests(uiTests, { ...serialOpts, beforeEach: noteReuseTest });
  } finally {
    await finishProcessReuse();
  }
  if (opts?.summary ?? true) {
    console.log(
      `\n✅ ${opts?.heading ?? "run-almost-all"}: ${tests.length} tests passed in ${formatDuration(performance.now() - t0)}`,
    );
  }
}

if (import.meta.main) {
  await runSuiteMain(testit);
}
