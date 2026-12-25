# Better DOCX rendering

Port the generic part of the DOCX converter of
[sumatrapdf-plus](https://github.com/dengxibo/sumatrapdf-plus) (remote `plus`, reviewed
up to `428407f303`, file `mupdf/source/html/office.c`, ~6,600 lines).

Today `ext/mupdf/source/html/office.c` turns a DOCX into bare `<p>` elements: no bold,
sizes, colors, alignment, lists, tables, links or images; headings only when the style id
is the English `Heading1`..`Heading6`.

## Design

- The converter is our own file, `src/mupdf/docx.c` + `docx.h` (see
  `src/mupdf/README.md`), not a rewrite of `office.c`. The only change to `ext/mupdf` is a
  call at the top of `fz_office_to_html`, recorded as `ext/patches/0131-office-docx-converter.patch`:

  ```c
  // The whole HTML document for a DOCX, NULL if the package isn't one (XLSX, PPTX, HWPX).
  // buf or zip is the package, as in fz_office_to_html.
  fz_buffer *docx_to_html(fz_context *ctx, fz_buffer *buf, fz_archive *zip);

  // Paper size of the first section in points. 0 if stm isn't a DOCX or has none.
  // Leaves stm where it was.
  int docx_page_size(fz_context *ctx, fz_stream *stm, float *w, float *h);
  ```

- XLSX, PPTX and HWPX keep going through the existing code, byte for byte.
- The output is plain HTML + CSS that our layout already supports. **No changes to
  `html-layout.c`, `html-parse.c` or `css-*.c`.** Where layout can't express something, pick
  the closest supported form and list it under "Known gaps" below.
- `docx_page_size` is used by `EngineMupdf` (add it to `src/libsumatrapdf.def`): a DOCX is
  laid out at its own paper size unless the user set `EBookUI.LayoutDx` / `LayoutDy`.
  Margins go in the document's `@page` rule, so `EBookUI.Margin` still wins.
- Sizes in the document are absolute points. The layout size must be in the same unit: do
  not `DpiScale` a paper size without checking what `pt` means in the layout.

## Take from the fork, and don't

Take (adapt, don't paste blindly): `word_measure_twips`, style table and `basedOn`
resolution, theme and default fonts, numbering tables and `word_num_take`,
`word_format_list_value`, `word_expand_lvl_text`, run and paragraph properties, table
borders (`word_tbl_border_*`, `word_resolve_*_borders`), `vMerge` / `gridSpan`, relationships,
bookmarks and hyperlinks.

Don't take:

- everything that guesses from the text: `word_infer_text_heading_level`,
  `word_structural_heading_depth`, `word_looks_like_*`, signoff / roster / hongtou / date line
  code, "2.xxx 3.xxx" splitting, printed TOC replacing the outline
- `lastRenderedPageBreak` (Word's own pagination, wrong with other fonts)
- `wpage:` ids and anything else that needs their `html-layout.c`
- VML vector drawing, EMF / WMF, encrypted files, Word automation
- running headers and footers (layout has no place for them)

Style names are matched by `w:name` and `w:outlineLvl`, never only by `w:styleId`, which is
localized ("Überschrift1", "1", "a3").

## Rules for the code

- DOCX files are untrusted. Escape all text and attribute values. Bound the recursion
  (nested tables, `basedOn` and `numbering` cycles) and every count or size that comes from
  the file (`gridSpan`, `ilvl`, `numId`, twips). A broken part (styles, numbering, one
  image) is skipped with `fz_warn`; only a missing or broken main part fails.
- MuPDF exceptions: `fz_var` everything assigned in `fz_try` and used after, free in
  `fz_always`. Rethrow `FZ_ERROR_TRYLATER` / `FZ_ERROR_SYSTEM`.
- Accept both the transitional and the strict namespaces, and any prefix:
  `fz_xml_is_tag` ignores prefixes, attributes need a helper that tries `w:x` and `x`.
- Don't emit a `<span>` for a value equal to the inherited one: large files repeat the same
  properties on every run.
- C as in the other `src/mupdf` files; short comments, no history in them.

## Phases

Each phase builds both apps, adds to `tests/docx-rendering.ts` and leaves everything passing.

1. **Text** (done). `docx.c`, the hook, build files (premake + `vs2022` + ng), patch 0131, page size
   and margins. Styles (`docDefaults`, `basedOn`, paragraph + character + run), theme fonts.
   Runs: bold, italic, underline, strike, caps, small caps, color, highlight, shading, size,
   font, super / subscript, spacing, hidden text. Paragraphs: alignment, indents, spacing,
   line height, borders, shading, `pageBreakBefore`, page breaks, headings `<h1>`..`<h6>` for the
   outline. `w:br`, `w:tab`, `w:sym`, `w:noBreakHyphen`. Tracked changes: show `w:ins`, hide
   `w:del`. `w:sdt`, `w:smartTag`, `mc:AlternateContent` (one branch only).
2. **Lists, links, notes** (done). Numbering with levels, restarts, `lvlOverride`, `lvlText`, hanging
   indent. External and internal links (elements and `HYPERLINK` fields), bookmarks. Field
   results shown, field codes not. Footnotes and endnotes: reference linked to the note at
   the end of the document.
3. **Tables** (done). Grid widths, borders (table, style, cell, conditional header row), shading,
   `gridSpan`, `vMerge`, cell margins and vertical alignment, table alignment and indent,
   nested tables.
4. **Images, sections, robustness** (done). Inline and anchored images from `a:blip` and
   `v:imagedata` at their `wp:extent` size, text box contents, section breaks as page breaks,
   columns ignored, equations as a line of text. Damaged and hostile files. In the app the
   engine gives the layout an empty tree archive that the converter puts the images in, so
   they are read by name and stored once; other callers get `data:` URIs.

Then a review of the whole diff and a fix pass.

## Verification

- `tests/docx-rendering.ts` generates its files (`makeZip` in `tests/util.ts`, see
  `tests/office-viewing.ts`) and checks positions, fonts and sizes in structured text and a
  few pixels, not the generated HTML. Each check must fail without the feature.
- Both apps; `tests/office-viewing.ts`, `tests/issue-6248.ts` and the epub / markdown tests
  still pass. Never build and test in parallel.
- `bun tests/lint-repo-rules.ts`, `bun cmd/check-clean.ts`.
- There is no Word or LibreOffice on the dev machine: real files are checked by eye.

## Known gaps

**Page and sections**

- Only the first section's paper size and margins. Columns are ignored; a `nextColumn`
  section is continuous. `evenPage` and `oddPage` start a new page, without a blank one.
- A DOCX without `w:pgSz` is laid out on the ebook page, its column widths left to the
  layout, except for nested tables.
- No running headers and footers (the layout has no place for them).
- `keepNext`, `keepLines` and widow control are ignored.
- `page-break-before` is ignored by `layout_block` in `html-layout.c`, so the converter breaks
  after an empty `<div>`. Breaks with nothing between them don't give a blank page.

**Text**

- One decoration per box: underline with strikethrough shows only the underline. Double,
  wavy and colored underlines are a plain underline, double strikethrough is single.
- `w:beforeLines` / `w:afterLines` count only where there is no `w:before` / `w:after`
  beside them; Word prefers the lines.
- No letter spacing: `w:spacing` on runs, `w:w` and kerning are ignored.
- No tab stops: a tab is a fixed gap of 4 spaces, without alignment or leaders.
- Line height: "single" is 1.2 × the font size; "at least" compares with the paragraph
  style's size.
- Small caps need a font with the `smcp` feature. All caps uppercases the text, so copied
  text is uppercase.
- Paragraph borders are not joined between neighbors and there is no `between` border.
  Pattern shading is ignored; character shading set by a paragraph style paints the
  whole block.
- Theme colors and tints (the `w:val` fallback is used), per-script theme fonts and `w:hint`
  are not done. East Asian characters get the `eastAsia` font by code point range.
- `EBookUI.FontSize` has no effect on a DOCX: its sizes are absolute.

**Lists**

- The layout has no inline-block, so the text after a marker is put at the indent with an
  em space sized from the marker's measured width. It can be slightly off with a system
  font the converter measures differently, and copied text has the em space in it.
- A tab after a marker goes to the hanging indent, else to the next half inch.
- Picture bullets are a plain bullet. Number formats not handled are decimal.
- Symbol, Wingdings, Wingdings 2 / 3 and Webdings: only common characters are mapped to
  Unicode, the others stay in the symbol font, which Linux and Wasm may not have.
- Items in text boxes are counted after the paragraph that holds the box.

**Links and notes**

- A link inside the document scrolls to the target without the top margin, as in other
  ebooks (`fz_html` link resolution).
- A bookmark inside a table row goes to the start of the row.
- Link tooltips and target frames are ignored. A field whose instruction spans paragraphs
  loses its link.
- Only HYPERLINK fields link; REF, PAGEREF and TOC entries without one are plain text.
  Page numbers in fields are Word's cached ones.
- Note number format and start come from the settings or the first section; restarts per
  page or section and custom marks' links are not done. A second reference to the same note
  is not linked back. All notes are at the end of the document.

**Tables**

- At a page break a table has no line at the bottom of the page: a shared line is drawn
  by the cell below it. A row is only split between pages when it is taller than a page.
  Header rows (`w:tblHeader`) aren't repeated.
- The last row of a vertical merge is put below the merged cell when that is taller than
  the rows above it. The converter makes those rows taller from an estimate of the cell's
  text and pictures, so they can be a line too tall or leave a small hole.
- A row height is a minimum, also for "exact". When every cell of a tall row is centred or
  bottom aligned, the text is placed with padding from the same estimate.
- Lines have one owner: where a wide cell is under several cells with different borders,
  the strongest one is drawn over its whole width.
- A table wider than the page is scaled to it, but not its text, and a word wider than
  its column overflows. So does a table wider than a narrower `EBookUI.LayoutDx`.
- Floating tables (`tblpPr`) are in the flow. `w:bidiVisual`, cell spacing
  (`tblCellSpacing`), diagonal borders, text direction, `w:noWrap` and `w:tcFitText` are
  ignored. Pattern shading is ignored; automatic text color stays black on dark shading.
- A vertical merge continued by a narrower cell ends there. Tables nested more than 6
  deep, with more than 64 columns or 500,000 grid cells are paragraphs. Of a chain of
  table styles only 4 count.

**Pictures, text boxes and drawings**

- Anchored pictures are in the line where they are anchored: no position, no wrapping,
  no "behind text".
- Cropping (`a:srcRect`), rotation, flipping, recoloring and picture borders are ignored.
- The app's CSS forces `height: auto` on images, so a picture stretched out of its own
  proportions has them back there.
- EMF and WMF, and pictures that are missing or broken, are a box with the description.
  At most 200 such boxes.
- Linked pictures are never read. SVG pictures without a bitmap copy are only shown in the
  app.
- Shapes, charts and SmartArt are not drawn; of a shape only its text box is kept, after
  the paragraph that holds it.
- Limits: 4096 different pictures, 64 MB each and 256 MB together, 64 megapixels. A picture
  used many times is one copy in the app, one per use with `data:` URIs, and MuPDF's layout
  makes an image object per use.

**Equations**

- A line of text: fractions as a/b, sub- and superscripts, roots, delimiters and sums.
  Matrices, limits, accents and the like are only their text.

**Packages**

- Backslash entry names are only handled for DOCX.
- A package with no `w:document` main part that isn't plainly a Word one (no
  wordprocessingml content type, nothing under `word/`) still goes to MuPDF's converter,
  which can loop for minutes on a damaged one (`load_footnotes`).
