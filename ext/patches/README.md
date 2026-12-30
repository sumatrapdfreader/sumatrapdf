# Our changes to mupdf, as patches

`ext/mupdf` is a vendored copy of mupdf that we have edited in place. That makes
updating painful: there is no record of *what* we changed or *why*, so every
update means re-deriving our changes from a 1400-file diff.

This directory is that record. Each `.patch` is one logical change against the
mupdf revision we vendored, in `git diff` format, with a description of what it
does and why. Whole files of our own that are compiled into the `mupdf` project
are not patches: they live in `src/mupdf/` (see its README) and are not part
of the vendored tree at all.

**Base revision: mupdf `1.28.7`** (tag `1.28.7`, commit `7f219ad86`), the
version recorded for mupdf in `ext/versions.txt`. Paths in the patches are
relative to `ext/mupdf`, so `-p1` from inside that directory.

## The patches

| Patch | What |
| --- | --- |
| `0001-tools-usage-say-sumatrapdf` | usage text names `SumatraPDF <tool>`, not `mutool` |
| `0002-tools-reset-fz-optind` | tool mains can be called more than once in-process |
| `0003-signatures-windows-pkcs7` | tools use our Windows CryptoAPI pkcs7 helper (`src/mupdf/pkcs7-windows.[ch]`) instead of OpenSSL |
| `0004-console-io-for-gui-subsystem-exe` | stdio for a GUI-subsystem exe (#5677, #5665, #5681) |
| `0005-pdfinfo-to-buffer` | `mutool info` output as a buffer, for the properties window |
| `0006-jpeg-xr-via-windows-wic` | JPEG-XR decoding through the Windows WIC codec |
| `0007-thread-local-secret-contexts` | harfbuzz / openjpeg context smuggling is not thread safe |
| `0008-report-last-uncaught-throw` | an uncaught `fz_throw` reaches the crash report |
| `0009-forms-cp1250-latin2-encoding` | Central European Latin in form fields (#5404) |
| `0010-tounicode-from-coded-glyph-names` | `G45` / `g0045` / `C65` glyph names (#3219) |
| `0011-tounicode-cp1251-cyrillic` | Cyrillic Type1 fonts with identity-Latin ToUnicode (#5873) |
| `0012-pdf-external-file-streams` | app callback for streams that point at an external file |
| `0013-xml-recover-from-mismatched-close-tags` | badly nested FB2 / HTML (#5792) |
| `0014-html-bound-generate-boxes-recursion` | stack overflow on deeply nested markup |
| `0015-css-user-stylesheet-important-wins` | user-origin `!important` outranks inline style |
| `0019-freetype-enable-zlib-and-brotli` | our freetype has them; upstream's slim config does not |
| `0025-webp-images` | decode WebP via libwebp (`HAVE_WEBP`) so EPUB/HTML/MOBI/CBZ can show `.webp` (#3415) |
| `0027-webp-iccp-without-demux` | apply a WebP `ICCP` chunk via our own RIFF walk (no libwebp demux) |
| `0032-pdf-appearance-unrendered-annots` | placeholder AP for Movie/Screen/3D/RichMedia/Watermark/PrinterMark/TrapNet/Projection |
| `0033-pdf-appearance-markup-movie-poster` | highlight default yellow, markup `/Rect` if no QuadPoints, skip 0-width unfilled Square/Circle, Movie `/Poster` as AP |
| `0036-ocg-usage-event-on-visible` | PrintState/ViewState ON draws the OCG even if it is in the config `/OFF` list (#6101) |
| `0038-html-css-background-image` | CSS `background-image` / `-size` / `-position` / `-repeat` on block boxes; fixed-layout scan EPUBs were blank (#6131) |
| `0039-md-empty-buffer-nul-scan` | empty markdown: `len-1` underflow in `fz_md_to_html` (#6143) |
| `0040-svg-css-class-styles` | SVG `class="st0"` resolved against the `<style>` sheet; such files drew all black (#2155) |
| `0042-merge-backwards-range-bookmarks` | `merge` with a range like `3-1` renumbers the bookmarks too |
| `0043-merge-exit-code-on-failure` | `merge` exits 1 when an input or the save fails |
| `0044-svg-unsized-image` | `<image>` with no width/height uses the raster's pixel size; a percentage `<svg>` with no viewBox adopts that size (#6266) |
| `0045-console-utf8-via-writeconsolew` | UTF-8 to a Windows console through `WriteConsoleW`; the CRT failed the write on a DBCS code page (#6276) |
| `0046-grep-keep-page-of-pending-line` | `grep` read a text page the search had already dropped (#6276) |
| `0047-jpeg-xl-pdf` | JPEG XL images and PDF `/JXLDecode` via jxldec (`src/mupdf/load-jxl.cpp`) |
| `0048-pdf-compress-enum` | `compress=flate` and `compress=brotli` reach the enum; a non-boolean used to be taken as success |
| `0049-merge-catch-bad-write-options` | `merge -O` reports an unknown option instead of aborting with no `fz_try` |
| `0050-rearrange-pages-keep-old-parent-tree` | `pdf_rearrange_pages` keeps the old structure `/ParentTree` alive while it is still read; Merge PDF on a tagged PDF used freed memory |
| `0051-js-execute-contain-errors` | `pdf_js_execute` reports an error instead of rethrowing it on the JS context, which has no `fz_try` on a render thread |
| `0052-js-event-results-no-throw` | `pdf_js_event_*` results return NULL when out of memory and the `pdf-form.c` callers throw on their own context |
| `0053-pdf-sign-docmdp-certify` | a signature field with `/SumatraCertify` 1..3 signs as a certifying signature: DocMDP `/Reference` and catalog `/Perms` written inside the signed section; a field's `/Lock /P` (PDF 2.0 lock after signing) is copied into the FieldMDP transform (discussion #6315) |
| `0054-epub-linear-no-last` | EPUB spine items with `linear="no"` (footnotes, endnotes) are paged after the reading order, not where they sit in the spine; XHTML manifest items no itemref names are paged after those, so links reach them (#5803) |
| `0055-svg-data-uri-parameters` | SVG image data URIs accept media-type parameters before `;base64` (#6322) |
| `0056-html-svg-percent-size` | SVG percentage dimensions resolve against the HTML page viewport (#6324) |
| `0057-scalable-image-device-size` | SVG / display-list images rasterize at the zoomed size instead of a fixed 96 dpi; fixed-layout EPUB pages were blurry (#6330) |
| `0058-unwrap-display-list-image` | `fz_unwrap_display_list_image`: the one raster an SVG draws, so Save Image / copy keep its bytes and resolution (#6330) |
| `0059-svg-text-path` | SVG `<textPath>` places glyphs along the referenced path; such text used to pile up at the origin (#6332) |
| `0060-pdf-update-object-keeps-stream` | `pdf_update_object` carries a stream over when the entry moves to a new xref section; a stream added in the session lost its data on a `garbage=3` save |
| `0061-stext-tall-font-glyph-ink` | a font box taller than 2em (font bbox used as ascent/descent) gives selection quads a 1em box grown to the glyph ink (#6348, #6710) |
| `0062-svg-rgba-font-face` | SVG `rgba()` colors and `@font-face` data URI fonts (WOFF/TTF) in `<style>`; such text drew black in Times (#6339) |
| `0063-epub-fixed-layout-page` | an EPUB chapter whose viewport gives width and height is one page of exactly that size, without the `@page` margin; such books had blank pages between chapters (#1293) |
| `0064-html-css-transform` | CSS `transform` / `transform-origin` on blocks and `position:absolute` on inline boxes; InDesign fixed-layout text (`scale(0.05)` around per-word positioned spans) ran off the page (#1293) |
| `0065-grep-catch-bad-options` | `grep -S` / `-O` report an unknown option instead of aborting with no `fz_try` |
| `0066-murun-name-tree-null` | `run` scripts: embedded-file and name-tree helpers work on PDFs without `/Names` and on trees with `/Kids` |
| `0067-murun-get-array-index` | `run` scripts: multi-key `PDFObject.get()` indexes an array with its own key, not the first one |
| `0068-rich-text-content-box-right-edge` | rich (`/DS`, `/RC`) free text pads the right side like the left; centered styled text sat left of center (#6385) |
| `0069-type1-shading-sample-grid` | function-based (type 1) shadings: 64-cell sample grid refined where colors jump, draw no finer than ~2 device px; Edge-printed PDFs rendered 16x slower (#6402) |
| `0070-css-content-strings-only` | pseudo-element `content` renders only a string; `counters(...)` rendered its function name (#6409) |
| `0071-fallback-font-cache-bold` | bold system fallback fonts cached apart from regular; a bold heading made later regular CJK text bold (#6420) |
| `0072-html-media-link` | `<video>` / `<audio>` drawn as its poster or a `[video: name]` label linking to the media file, which the app opens in the system player (#6421) |
| `0073-epub-footnotes` | EPUB 3 `<aside epub:type="footnote">` moved to the end of its chapter; `<a epub:type="noteref">` links get `FZ_LINK_FLAG_NOTEREF` so the app shows the note in a popup (#6431) |
| `0074-pdf-raw-key-password` | a password of `PDF_RAW_KEY_PASSWORD_PREFIX` + the key in hex unlocks a PDF, so tools can re-open one unlocked with a remembered key |
| `0075-pdfbake-password` | `pdfbake -p`: it could not open a password-protected PDF |
| `0076-pdfinfo-to-buffer-password` | `pdfinfo_to_buffer` takes a password, for PDF Info on a password-protected PDF |
| `0077-html-image-first-on-empty-page` | a page-tall image first in a chapter no longer leaves a blank page before it |
| `0078-css-invalid-color-ignored` | an invalid CSS color is ignored, not black: `background-color:whi` hid the text of LIT books |
| `0079-html-word-width-cache` | word widths are cached while measuring, shaping dominated loading big books |
| `0080-bidi-skip-ltr-only-text` | no bidi resolve passes for text with no RTL or explicit types |
| `0081-html-pre-wraps` | `pre` defaults to `pre-wrap`: pages can't scroll, a book made from a text file lost most of each line |
| `0082-html-table-margin-auto` | `margin-left` and `margin-right` `auto` center a table; RTF's `\trqc` needs it |
| `0083-pdf-appearance-rtl-plain-text` | free text / form text lines get `dir="auto"`, so Persian, Arabic and Hebrew lines run right to left |
| `0084-stext-rtl-clusters` | copied Arabic keeps diacritics and ligatures in logical order: RTL clusters survive the bidi run reversal (#6485) |
| `0085-html-cjk-generic-font-and-justify` | CJK text in a generic font family uses the system CJK font for the whole run, so its punctuation is full width; justified CJK lines are spread between the chars (#6500) |
| `0086-html-links-skip-offpage-boxes` | loading a page's links skips boxes above or below it instead of walking the whole document |
| `0087-fitz-subsample-gray-fast-path` | subsampling a one component pixblock (a downscaled bitonal scan) uses a direct, vectorizable loop |
| `0088-svg-clip-path` | SVG `clip-path` referencing a `<clipPath>` clips the element, so plots stay inside their axes (#6544) |
| `0089-pdf-undo-purge-resource-cache` | undo / redo drop cached font / colorspace / image resources for the objects they swap, so a free text edited after an undo doesn't use a missing font (#6549) |
| `0090-pdf-fit-rich-text-in-autosize-field` | an auto-size single-line text field shrinks Thai / Hindi / Arabic text to fit instead of wrapping it out of sight |
| `0091-pdf-free-text-vertical-align` | a free text's `/DS` `vertical-align:middle\|bottom` puts its text in the middle or at the bottom of the box (text box Vertical Alignment) |
| `0092-markdown-hard-line-breaks` | open Markdown with soft line breaks preserved for the fixed-page view |
| `0093-redact-actualtext-despite-alt` | redaction keeps editing a tagged element's `/ActualText` when its `/Alt` (a description) doesn't match the text; `/ActualText` kept the redacted words |
| `0094-html-outline-targets-one-walk` | an HTML / FB2 / MOBI outline is resolved in one walk of the tree (`fz_find_html_targets`), not one per entry; long books took seconds to open |
| `0095-pdf-dest-rotated-page-axes` | a link / bookmark destination on a page rotated 90 or 270 degrees keeps the right coordinate; `/XYZ null 500` went to a made-up height |
| `0096-pdf-signature-widget-error` | creating a signature field that fails reports the error instead of returning the deleted widget, which Sign PDF went on to sign |
| `0097-scalable-image-subarea-ctm` | a partly visible SVG / display-list image (a tile of a zoomed page) was stretched over the whole image; after `0057` |
| `0098-pdf-password-field-appearance` | a password field's appearance stream has one `*` per character; the typed password was saved in the clear |
| `0099-pdf-combo-display-text` | a combo box with [export, display] options shows the display text; it showed the export value ("2") |
| `0100-dirname-backslash` | `fz_dirname` splits on `\` too on Windows; a document opened by its Windows path got `.` as its folder, so an HTML page's relative images weren't found |
| `0101-pdf-font-resource-ttc-face` | two faces of a `.ttc` added to a PDF are two fonts; the second got the first one's glyphs |
| `0102-pdf-tounicode-surrogates` | an embedded font's ToUnicode gives emoji / rare CJK as UTF-16 surrogate pairs, not `<1f600>` |
| `0103-html-size-counts-images` | an HTML / EPUB chapter's size in the store counts its images (`<img>`, CSS backgrounds); image-heavy books were undercounted |
| `0104-pdf-abandon-purge-resource-cache` | an abandoned edit forgets the cached fonts / images of the objects it rolls back, like undo (`0089`) |
| `0105-pdf-form-reset-keeps-appearance` | a form reset switches checkboxes / radio buttons with their own appearance, not a regenerated generic one |
| `0106-pdf-script-button-value` | a checkbox / radio value set by a script (or our radio toggle) is a name in `/V`, and buttons keep their own appearances |
| `0107-html-aat-deleted-glyph` | a glyph an Apple font's morx shaping deleted (0xFFFF) isn't drawn |
| `0108-html-draw-abort-cookie` | drawing an HTML / EPUB page stops when the render is aborted |
| `0109-pdf-appearance-encoding-check` | form text the simple writer can't encode in the encoding it picks ("x ≈ 5", "Привет ™") takes the rich layout instead of replacement characters; after `0009` |
| `0110-svg-image-preserve-aspect-ratio` | an SVG `<image>` keeps its aspect ratio (`preserveAspectRatio`, default `xMidYMid meet`); it was stretched to its box; after `0044` / `0056` |
| `0111-stext-hangul-word-spaces` | infer word spaces after Hangul using the existing glyph-gap threshold (#6625) |
| `0112-stext-reflow-line-breaks` | keep the source separator at reflowed line and page breaks (#6635) |
| `0113-epub-media-overlays` | expose the EPUB archive and lay out fragment rectangles for recorded narration |
| `0114-pdfocr-text-only` | optionally write only the OCR text layer so it can be added to an existing page |
| `0115-pdfocr-grayscale-rows` | advance the source row when preparing a grayscale image for OCR |
| `0116-tessocr-utf8-language-path` | open Tesseract language files from UTF-8 paths on Windows |
| `0117-pdfocr-external-recognizer` | build invisible PDF text from an external OCR engine's positioned words |
| `0118-epub-link-paragraph` | expose the laid-out paragraph at a link fragment for precise citation previews (#6655) |
| `0119-epub-toc-nav-fallback` | an EPUB whose NCX is missing, broken or empty uses its nav document for the table of contents; a bad NCX or nav no longer fails the whole book |
| `0120-pdf-text-stamp-appearance` | a stamp with `/Name /SumatraText` draws its `/Contents` as framed bold text in any script; `pdf_sumatra_text_stamp_size()` measures it (custom stamps) |
| `0121-html-image-vertical-align-line-height` | an image with `vertical-align: middle` (text-top, sub, ...) gets line room below the baseline; a page-tall one was drawn halfway down the page and ran onto the next (#6677) |
| `0122-html-count-pages-without-trailing-margin` | an HTML / EPUB chapter's page count stops at the last drawn line or decorated block; a trailing html / body margin made a blank last page (#6677) |
| `0123-pdf-dests-fall-back-to-name-tree` | a named destination missing from the catalog `/Dests` dictionary is looked up in the `/Names /Dests` tree; with both, links went nowhere (#6709) |
| `0124-stroke-thick-tiny-curves` | a stroke wider than the curve it follows is solid: joins inside a flattened curve went straight across the inner side, which folded back and cut a hole (Acrobat ink clicks rendered as hollow rings, #6712) |
| `0125-html-svg-fit-css-box` | an inline `<svg>` with a percentage size takes its shape from the `viewBox` and is fitted into its CSS box (`preserveAspectRatio`); it was drawn on a letter page and stretched, squashing the pictures of fixed-layout EPUBs; after `0044` / `0056` / `0110` (#6725) |
| `0126-pdf-repair-xref-without-catalog` | an xref whose `/Root` names an object it doesn't have (it numbers objects 0..11, the file's are 24..34) is repaired; the document had no pages (ACDSee slide shows) |
| `0127-pdfposter-percent-margin` | `poster -m 10%` overlaps the tiles by 10% of a tile, not 1% |
| `0128-css-rgba-alpha` | the alpha of CSS `rgba()` is 0..1, not 0..255; opaque text was invisible |
| `0129-css-import` | HTML / EPUB style sheets named by `@import` are loaded |
| `0130-pdf-crop-box-without-area` | a `/CropBox` of `[0 0 0 0]` or off the paper is ignored; the page was blank and US Letter size |
| `0131-office-docx-converter` | a DOCX is converted by our `src/mupdf/docx.c`, which keeps styles, fonts, formatting and page margins; `office.c` only showed bare paragraphs |
| `0132-pdf-highlight-single-fill` | fill a highlight's quads together so overlapping lines keep a uniform color (#4545) |
| `0133-pdf-ink-highlight` | retain Multiply blending for freehand highlighters (#6700) |
| `0134-convert-catch-unreadable-stylesheet` | `convert -U` reports a stylesheet it can't read instead of aborting |
| `0135-zxing-3` | use ZXing-C++ 3 writer options and recognize barcode format variants |
| `0136-pdf-vertical-punctuation` | use the font’s OpenType vertical punctuation when a substitute CID font lacks Unicode presentation forms |

That is the whole list: `ext/mupdf` is byte-for-byte `1.28.7` plus these
patches, and nothing else.

## Backports

A patch named `backport-*` is an upstream commit we apply early, because it is
on mupdf `master` but not in the release we vendor (the `1.28.x` tags come off a
maintenance branch that forked before it). **Delete it when the vendored mupdf
moves past the commit it names** — otherwise the next update will try to apply
a change the base already contains.

Prefer a backport to a patch of our own whenever upstream has fixed the same
thing: it is code we do not have to re-merge, and upstream usually covers more
cases. Check before writing a new patch, and check again at each update, since
upstream may have caught up. At 1.28.5 every backport we carried was in the
release, and so were our own svg `<g>` font attributes, the pdf-op-run double
free, the poster page-tree fix and the mujs regexp include (mupdf now has its
own regex engine).

## Applying them

```sh
git -C ~/src/mupdf worktree add /tmp/mupdf-new <new-tag>
cd /tmp/mupdf-new
git config core.autocrlf false   # else git apply writes CRLF on Windows
for p in ~/src/sumatrapdf/ext/patches/0*.patch; do
    git apply --3way "$p" || echo "needs hand-merging: $p"
done
```

Work through whatever needs hand-merging, copy the result over `ext/mupdf`
(keeping our file selection — we vendor a subset, not the whole tree), update
`ext/versions.txt`, and then regenerate this directory so the patches are
against the *new* base.

A conflict is sometimes good news: upstream may have fixed the same thing. That
is what happened to the old `0019-stext-device-guard-null-line` in 1.28.2 —
mupdf added the identical `cur_line &&` guard, so the patch was deleted rather
than re-merged. Always read the conflict before resolving it.

## Verifying them

Applying every patch to a pristine base must reproduce `ext/mupdf` exactly:

```sh
mkdir /tmp/check
git -C ~/src/mupdf -c core.autocrlf=false -c core.eol=lf archive 1.28.7 | tar -x -C /tmp/check
cd /tmp/check
for p in ~/src/sumatrapdf/ext/patches/*.patch; do git -c core.autocrlf=false apply "$p" || echo "FAIL $p"; done
diff -r /tmp/check ~/src/sumatrapdf/ext/mupdf   # only reports files we do not vendor
```

That is a byte comparison, and it passes for all 1410 vendored files as of this
writing. Keep it that way: if it starts reporting a vendored file, either a
patch is missing or the vendored tree drifted.

## Line endings

`ext/mupdf` uses LF throughout, like upstream, and the patches are LF-only. Do
not let an editor or a checkout rewrite it to CRLF: the repo's `.gitattributes`
sets `* -text`, so whatever bytes get committed are what everyone gets, and a
CRLF file would break the byte comparison above for no reason.

## Keeping this current

When you change something under `ext/mupdf`, add or update a patch here in the
same commit. A change that only lives in the vendored tree is a change that the
next update will silently drop.
