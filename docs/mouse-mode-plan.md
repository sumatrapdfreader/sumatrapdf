# Mouse mode plan

Goal: a `MouseMode` setting and a `CmdSetMouseMode <mode>` command that make
the left mouse button act like the tools of Acrobat and Foxit (Select, Hand,
Marquee Zoom), with today's behavior as the default. Replaces the unreleased
`DisableLeftDragPan` setting (#6444) and fixes #6697.

## Behavior

`MouseMode` (string enum, default `default`):

| value     | left drag over text | left drag elsewhere | idle cursor over a page |
|-----------|---------------------|---------------------|-------------------------|
| `default` | select text | pan | I-beam on text, arrow elsewhere |
| `select`  | select text | select text (from the nearest glyph) | I-beam on the whole page |
| `hand`    | pan | pan | open hand; closed hand while dragging |
| `zoom`    | rectangle, zoom to it on release | same | magnifier (crosshair until a cursor exists) |

- `default` is today's behavior and matches the Acrobat / Foxit Hand tool
  with "Make Hand tool select text" on, so Foxit needs no value of its own.
- `select` is today's `DisableLeftDragPan = true` plus the I-beam cursor
  over whitespace (the #6697 complaint).
- `zoom`: a click without a drag zooms in one step, keeping the clicked
  point under the mouse (as Ctrl+wheel does); Ctrl+click zooms out one step.
  A click on a link follows it. A rectangle too small to be a drag counts as
  a click. No selection is left behind; Ctrl+drag stays a rectangle
  selection. A double-click is two clicks.

Same in every mode:
- links can be clicked (also in `hand`), annotations edited, form fields used
- Shift + left drag and right drag pan, Ctrl + left drag makes a rectangle
  selection (so `hand` can still select)
- touch, presentation mode, reading bar, laser pointer, measure, annotation
  placement and signature placement keep their own handling (they run before
  the mode is looked at)
- image drag-out and drag-out of selected text: `default` and `select` only

Persistence:
- one global mode, not per window or tab
- `CmdSetMouseMode` stores the mode in `gSettings->mouseMode` and saves the
  settings, except `zoom`: it applies for the session only and leaves the
  saved value alone (keep the session mode in a global next to gSettings,
  initialized from the setting at startup and when settings are reloaded)
- `MouseMode = zoom` in the settings file is honored at startup

## Command

`CmdSetMouseMode`, string argument `mode` (the default argument):
`default`, `select`, `hand`, `zoom`.
- `[CmdSetMouseMode hand]` sets the mode
- with no argument it cycles default -> select -> hand -> zoom -> default
- an unknown value: notification listing the valid values (same as
  `CmdSetDocumentColorsFollowTheme`, `src/shared/SumatraPDFCommon.cpp:1895`)
- on change: short notification "Mouse mode: Hand" (translated mode names),
  cursor updated at once (no wait for the next mouse move)

Menus and palette, modeled on themes (`src/shared/Theme.cpp:589`,
`AppendThemesToMenu` in `src/Menu.cpp:304`, radio check at `src/Menu.cpp:894`):
- at startup create one custom command per mode with
  `CreateCustomCommand(..., CmdSetMouseMode, NewStringArg(kCmdArgMode, mode),
  name)`, names "Mouse Mode: Default" / "Select Text" / "Hand" / "Marquee
  Zoom"; remember first/last ids for `CheckMenuRadioItem`
- the four appear in the command palette (unlike themes) so the base
  `CmdSetMouseMode` (cycle) is listed as "Mouse Mode: Next"
- **Mouse Mode** submenu with the four as radio items in the canvas context
  menu (`src/shared/MenuDefs.cpp`, near Zoom To Selection) and in the View
  menu
- no default keyboard shortcuts: H, Z, V and Space are taken
  (`src/shared/Accelerators.cpp`); users bind via `Shortcuts`

## Rules for every phase

- Both apps: the orig app (`src/`) and ng (`src/ng/`). Files in
  `src/shared/` and `src/base/` are built by both; build both with
  `bun cmd/build.ts -dbg` and `bun cmd/ng-build.ts -dbg`.
- clang-format touched files (`bun cmd/format.ts <files>`).
- Follow AGENTS.md: enums over bool params, `len(x)`, minimal diff.
- Re-verify line numbers; they drift.
- Never commit.

## Phase 1: setting, enum, command plumbing

1. `cmd/gen-settings.ts` and `cmd/ng-gen-settings.ts`: remove
   `DisableLeftDragPan` (field ~1956 / ~1918 and the ordering lists ~2817 /
   ~2769). Add `field("MouseMode", Str, "default", ...).enum(["default",
   "select", "hand", "zoom"]).ver("3.7")` in its place; the description lists
   the values as in the table above. Regenerate (`Settings.h/.cpp` in both
   apps, `docs/test/SumatraPDF-settings.txt`).
2. `src/shared/`: `enum class MouseMode { Default, Select, Hand, Zoom }`,
   `MouseMode MouseModeFromStr(Str)`, `Str MouseModeToStr(MouseMode)`,
   `MouseMode GetMouseMode()` (session value), `SetMouseMode(MouseMode)`
   (applies the persistence rule above). Unknown setting values read as
   `Default`.
3. `CmdSetMouseMode` in `src/shared/Commands.h/.cpp` (new id, after the
   current last), arg `{CmdSetMouseMode, kCmdArgMode,
   CommandArg::Type::String}, // default`; `CommandAvailability.cpp`:
   always available, Home included (it sets a preference).
4. Handle the command in both apps (`src/SumatraPDF.cpp` near
   `CmdSetDocumentColorsFollowTheme`, and `src/ng/SumatraPDF.cpp`).
5. Per-mode custom commands, palette names, menu submenus and radio check
   (orig `src/Menu.cpp`, ng menu code).

## Phase 2: drag behavior

In `OnMouseLeftButtonDown` (`src/Canvas.cpp` ~1927,
`src/ng/gui/DocCanvas.cpp` ~3159), replace the `disableLeftDragPan` test:
- `default`: as now
- `select`: never pan off text (today's `DisableLeftDragPan = true`)
- `hand`: pan everywhere unless Ctrl is down (Ctrl -> `OnSelectionStart`);
  skip the text drag-out and image drag-out branches
- `zoom`: start a rectangle (`OnSelectionStart(..., forceRect)`) marked as a
  zoom rectangle (new `MainWindow` flag, both apps); skip drag-out branches
- link / annotation / widget / touch / tool branches above stay first

## Phase 3: marquee zoom

1. Factor the zoom math of `ZoomToSelection`
   (`src/shared/SumatraPDFCommon.cpp:2214`) into
   `ZoomToScreenRect(MainWindow*, Rect)` and use it from `ZoomToSelection`.
2. On left button up with the zoom flag set (both apps): drop the selection
   rectangle (`DeleteOldSelectionInfo`), then
   - rect at least a few pixels each way: `ZoomToScreenRect`
   - otherwise a click: zoom in one step (`CmdZoomIn` math) keeping the
     clicked point under the cursor; with Ctrl, zoom out one step
3. Esc during the drag cancels, as for a rectangle selection.

## Phase 4: cursors

1. Idle cursor (`SetTextOrArrorCursor` / `OnSetCursorMouseIdle`,
   `src/Canvas.cpp` ~3506 / ~3560; ng `SetTextOrArrowCursor`,
   `src/ng/gui/DocCanvas.cpp` ~2059): `select` -> I-beam when the point is on
   a page (`GetPageNoByPoint` valid); `hand` -> open hand; `zoom` -> zoom
   cursor. Link, annotation and widget cursors stay first.
2. orig: add `zoomin.cur` (and optionally an open-hand `.cur` if `IDC_HAND`
   is the pointing finger, which it is) to `src/SumatraPDF.rc`.
3. ng: gpui `CursorKind` has `OpenHand` / `ClosedHand` but no zoom cursor.
   Use `Crosshair` for now and list a `ZoomIn` cursor as a gpui gap; adding
   it goes in `../gpui-kit-cpp/src/gpui/` (never `ext/gpui`).

## Phase 5: tests and docs

1. `tests/issue-6444.ts`: `DisableLeftDragPan = true` -> `MouseMode =
   select`; keep its checks.
2. New `tests/mouse-mode.ts` (orig and ng via `-exe`): for each mode a left
   drag on blank page area and one over text, check scroll position /
   selection / zoom; `CmdSetMouseMode` without an argument cycles; `zoom` is
   not written to the settings file, `hand` is.
3. Docs in `../hack/webapps/sumatra-website/www/docs`
   (`docs/writing-docs.md`):
   - `Version-history.md` 3.7: replace the `DisableLeftDragPan` line with
     `MouseMode` / `CmdSetMouseMode` (fixes #6444, #6697)
   - regenerate `Advanced-options-settings.md`
   - document `CmdSetMouseMode` and its argument where commands with
     arguments are listed
4. `bun tests/lint-repo-rules.ts`, `bun cmd/check-clean.ts`.

## Open

- Acrobat's exact click behavior in Marquee Zoom was not checked; the
  click / Ctrl+click rule above is ours.
- Toolbar button for the mode: not in this plan.
