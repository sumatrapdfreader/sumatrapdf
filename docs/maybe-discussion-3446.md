# Highlight the target of EPLAN cross-reference links (discussion #3446)

Option A (recognize the pattern, no JavaScript) is implemented (2026-12-07).
Option B (run the JavaScript) is deferred; its notes are kept below.

- Discussion: https://github.com/sumatrapdfreader/sumatrapdf/discussions/3446
  (latest comment: #discussioncomment-20209305, with `examples.zip`)
- Related request: https://github.com/sumatrapdfreader/sumatrapdf/discussions/2562#discussioncomment-16889831
- The 2023 sub-bug from the same discussion (a /FitR link scrolled its target
  to the bottom of the window) no longer reproduces; `tests/discussion-3446-fitr.ts`
  (commit b6e4acd2ac) keeps it that way.

## What EPLAN PDFs do

EPLAN (electrical schematics) has hundreds of cross-reference links per page.
In Acrobat, following one blinks a red box around the target for 5 seconds.
That is JavaScript, not a PDF viewer feature: Edge, and Acrobat on files from
other tools, just jump.

All 624 links in the 4 sample files (Devices, Motor, PLC control, Power; all
single-page) have the same shape:

```
<< /S /GoTo /D [ <page> 0 R /Fit ] /Next <js> 0 R >>
<js>: << /S /JavaScript /JS (highlight(0, [68.0315, 90.1417, 90.7087, 113.74]);) >>
```

`highlight(pageIndex, [x0, y0, x1, y1])`: 0-based page, rect in PDF user space
(bottom-left origin). In the samples the page argument always matched the GoTo
page; unverified for multi-page projects.

Document-level script in catalog `/Names /JavaScript` (name `generalScript`):

```js
function finish() {
    app.clearInterval(interval);
    var oldDirty = dirty;
    removeField('Target');
    dirty = oldDirty;
}
function blinker() {
    var f = getField('Target');
    if (f != null) {
        var oldDirty = dirty;
        if (interval.counter++ % 2) { f.hidden = false; }
        else { f.hidden = true; }
        dirty = oldDirty;
    }
}
function highlight(page, coordinates) {
    var f = getField('Target');
    if (f != null) {
        app.clearTimeOut(timer);
        finish();
    }
    var oldDirty = dirty;
    var f = addField('Target', 'button', page, coordinates);
    f.lineWidth = 3;
    f.strokeColor = color.red;
    dirty = oldDirty;
    interval = app.setInterval('blinker()', 500);
    interval.counter = 0;
    timer = app.setTimeOut('finish()', 5000);
}
```

To inspect a sample: `out/dbg64/sumatrapdf-tool.exe clean -d in.pdf out.pdf`,
then grep for `/JS`.

## What we do now

- We follow the `/GoTo`. `/Fit` switches to Fit Page (`DestFromFzLinkDest` in
  `src/shared/EngineMupdf.cpp` maps it to `kZoomFitPage`), so on a big
  schematic you land zoomed out, as the file asks.
- The `/Next` JavaScript never runs: neither we nor MuPDF execute link actions.
- Instead (Option A) we read the box out of the `highlight()` call and flash
  our link-destination mark (#5945: `ShowLinkDestHighlight` in
  `src/shared/SearchAndDDECommon.cpp`) on it. A `/Fit` destination has no rect
  or point of its own, so without this nothing would be marked.

## Option A: recognize the pattern (implemented)

Same approach as the Altium / Xpedition menu links (`AppendJsMenuLinks` in
`src/shared/EngineMupdf.cpp`, #1198): parse the script text, never run it.
Shared code, so orig and ng both get it.

In `src/shared/EngineMupdf.cpp`:

- `ParseEplanHighlightCall`: finds `highlight(<int>, [<num>, <num>, <num>, <num>])`
  (whole identifier, whitespace allowed); normalizes the rect, rejects an
  empty one.
- `FindEplanHighlightInChain`: walks an action's `/Next` chain (dict or
  array, depth limit 8 against loops) for a JavaScript action with that call.
- `DocJsDefinesEplanHighlight`: guard against an unrelated `highlight()`: the
  catalog `/Names /JavaScript` scripts must contain `function highlight` and
  `addField`. Checked lazily, once per document
  (`EngineMupdf::eplanHighlightChecked`), and only when a page has a
  matching link, so other documents pay nothing.
- `ApplyEplanHighlights`, called after `AppendJsMenuLinks` when a page's links
  are built: walks the page's `/Annots` (MuPDF's `fz_load_links` loses
  `/Next`), and for a `/Link` whose `/A` is `/GoTo` with a matching `/Next`:
  - transforms the annotation's `/Rect` with the page ctm and matches it to
    the existing link destination by its source box (`pel->rect`; the
    destination's `GetRect()` is the target, #5944);
  - transforms the highlight rect with the *target* page's ctm and stores it
    on the destination as `markPageNo` (1-based, from the script's 0-based
    page) / `markRect`, separate from the source box and the scroll target.
- `HandleLinkMupdf`: after `ScrollTo`, calls the new
  `ILinkHandler::MarkDestination(pageNo, rect)` when `markPageNo > 0`.

`LinkHandler::MarkDestination` (`src/shared/MainWindowCommon.cpp`) calls
`ShowLinkDestHighlight(win, pageNo, rect, always = true)`: the document asks
for the mark, so it shows even with `HighlightLinkDestination` off (the
default). It uses the usual 2 s fade (`kHideLinkDestMarkDelayInMs`), not
Acrobat's 500 ms blink for 5 s.

Test: `tests/discussion-3446-eplan.ts` generates a 2-page PDF (link on page 1,
`/GoTo` page 2 `/Fit` with `/Next` `highlight(1, [...])`, plus the document
script), follows the link (`TestScrollToLink`) and checks the mark's page and
rect (`TestLinkDestHighlight` now reports `rect=x,y,dx,dy`); the same file
without the document script must get no mark. All 4 samples from
`examples.zip` show a mark on the first link.

Not done / open:

- Blinking like Acrobat. A small change to the `HideFwdSearchMarkAfter` timer
  steps, could be scoped to marks from `MarkDestination`.
- Multi-page EPLAN projects: the samples are single-page, so the script's
  page argument is trusted as is (out of range: no mark).

## Option B: real JavaScript support

Run EPLAN's script as Acrobat does. MuPDF is built with JavaScript
(`FZ_ENABLE_JS 1`, mujs) and we enable it per document for form
calculate / format / validate (`pdf_enable_js` in `EngineMupdf.cpp`, off with
the `DisableJavaScript` setting). That already loads the document-level
scripts (`pdf_js_load_document_level`), so `highlight()` gets defined.

What the script needs vs what `ext/mupdf/source/pdf/pdf-js.c` and
`ext/mupdf/source/pdf/js/util.js` provide:

| needed | status |
|---|---|
| document-level functions | present when JS is enabled |
| `color.red` | present (`util.js`) |
| `getField(name)` | present |
| `dirty` (get / set) | missing: `var oldDirty = dirty` throws ReferenceError, so nothing works |
| `addField(name, 'button', page, rect)` | missing |
| `removeField(name)` | missing |
| `Field.hidden` | missing (`Field.display` exists) |
| `Field.lineWidth`, `Field.strokeColor` | missing (`fillColor`, `textColor` exist) |
| `app.setInterval` / `clearInterval` / `setTimeOut` / `clearTimeOut` | missing; MuPDF has no event loop |
| running a link's action chain on click | missing: we never execute link actions; MuPDF's `pdf_execute_action_chain` (pdf-form.c) runs only for widget / page / doc events, which we don't call, and `pdf_first_annot` skips `/Link` |

Estimate: ~500-700 lines plus a MuPDF patch to maintain.

1. MuPDF patch (`pdf-js.c`; record it in `ext/patches/`, see its README),
   ~250-350 lines:
   - `Doc.dirty` property: a no-op, or backed by the app's modified state.
   - `Doc.addField(name, type, page, rect)`: create a widget (push button)
     on the page with `pdf_create_annot(..., PDF_ANNOT_WIDGET)` and the field
     dictionary in AcroForm; rect is in PDF user space. Return the Field.
   - `Doc.removeField(name)`: delete the widget and the field.
   - `Field.hidden` (maps to the annotation's Hidden flag, like `display`),
     `Field.lineWidth` (`/BS /W`), `Field.strokeColor` (`/MK /BC`), each
     regenerating the appearance stream.
   - Timers: `app.setInterval(expr, ms)` / `app.setTimeOut(expr, ms)` return
     an object (scripts set properties on it, e.g. `interval.counter`);
     `clearInterval` / `clearTimeOut` take it. MuPDF has no event loop, so add
     a host hook like `pdf_js_set_console`: `set_timer(id, ms, repeat)` /
     `clear_timer(id)`; the host calls back `pdf_js_fire_timer(js, id)`, which
     evaluates the stored expression.
2. Engine / app glue (shared, so orig and ng), ~150-250 lines:
   - On following a link: after the GoTo, walk the annotation's `/A` `/Next`
     chain and run JavaScript actions with `pdf_js_execute` on the engine's
     main `_ctx` (see the comment at `pdf_enable_js` in `EngineMupdf.cpp`:
     MuJS keeps the context it was created with). Also covers links whose
     `/A` is JavaScript; the Altium / Xpedition menu parsing must keep winning
     for those.
   - Timer hook on the UI thread (`uitask` / window timers). Cancel all
     timers when the document closes. Cap the number of timers and the
     minimum interval so a hostile file can't flood the app.
   - `app.alert` and friends: check what they do today for form JS.
3. Hard parts:
   - Concurrency: the script edits the document while render threads read
     it; every JS entry point (link click, timer) must hold the same document
     lock rendering takes (`ctxAccess`).
   - Re-rendering: the cached `pdf_page` must pick up the new widget (annots
     reload), and the page's cached renders must be invalidated on every
     blink, then repaint.
   - Unsaved changes: the temporary button must not mark the document
     modified (no save prompt on close), and must not be written if the user
     saves within the 5 s. Options: run inside a MuPDF operation and undo it,
     or treat fields created by JS as transient and strip them on save.
4. Test: generated PDF with EPLAN's document script and a link with `/Next`;
   follow the link, check a `Target` widget exists and its hidden flag
   toggles, is gone after ~5 s, and the document isn't modified.

Trade-offs:

- Following a link starts running document JavaScript: sandboxed (mujs, no
  file or network access), but new attack surface. `DisableJavaScript`
  turns it off.
- Other Acrobat-style link scripts start partially working; calls to APIs we
  don't implement throw, which is harmless.
- Exact Acrobat behavior (red 3 pt border, 500 ms blink, removed after 5 s)
  instead of an approximation.

## Recommendation

Keep Option A unless we want link JavaScript in general. In Option B, the
timers and transient document edits are most of the cost, and they're needed
for any script that animates something.
