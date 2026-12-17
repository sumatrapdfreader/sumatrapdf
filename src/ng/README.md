# SumatraPDF ng

The sources copied from `sumatrapdf-ng` evolve alongside the original Windows
app in `src/`. Ng targets macOS, Linux and WebAssembly; its Windows build is
for testing and comparison. Both use dependencies under `ext/`. Identical
files are shared from the original tree; `cmd/helper/ng-shared.ts` lists them.

Build with `bun cmd/ng-build.ts -dbg` or `-rel`. The host platform is the
default; `-mac`, `-linux` and `-wasm` select a platform. Linux builds launched
on Windows run in WSL Ubuntu. Wasm needs Emscripten.

Outputs live in `out/<platform>/<build-type>`:

| Platform | Debug           | Release         |
| -------- | --------------- | --------------- |
| Windows  | `out/win/dbg`   | `out/win/rel`   |
| macOS    | `out/mac/dbg`   | `out/mac/rel`   |
| Linux    | `out/linux/dbg` | `out/linux/rel` |
| Wasm     | `out/wasm/dbg`  | `out/wasm/rel`  |

On macOS the build also wraps the executable in `SumatraPDF.app`, which
declares the document types Finder offers it for (`cmd/helper/ng-mac-bundle.ts`).

Compiler and sanitizer variants add suffixes, such as `dbg-clang` and
`dbg-asan`. `-all` builds every target; `test_util -run -- -for-ai` runs the
base unit tests. `-run` launches SumatraPDF as a normal session, so it
saves and restores settings. Pass `-- -for-testing` for a throwaway run.

## Platforms

- Linux builds use the native toolchain, including WSL Ubuntu (`bun cmd/ng-build.ts -linux -dbg`; WSLg needs `DISPLAY`). Packages:
  `sudo apt install build-essential pkg-config libx11-dev libxcursor-dev libxi-dev libxrandr-dev libcairo2-dev libpango1.0-dev libgdk-pixbuf-2.0-dev libglib2.0-dev libssl-dev libxext-dev libwebkit2gtk-4.1-dev`
- macOS needs Bun and the Xcode command-line tools. Wasm needs Emscripten; Windows bootstraps `.work/emsdk` on first build. `-wasm -rel -run` serves `http://localhost:8085/`. Browser integration: `docs/wasm-host-api.md`.
- `-clang` selects clang-cl on Windows. `cmd/ng-dbg.ts` runs an ASan debug build under a debugger; `cmd/ng-dbg-control.ts` sends one `-dbg-control` command.
- Translations: `bun cmd/trans-dl.ts` (needs `TRANS_UPLOAD_SECRET`); without it builds are English-only.
- Versions are `yy.mm.dd[.n]` from `cmd/helper/ng-version.ts` (`-rev <n>` sets the suffix); version defines go to `SumatraConfig.cpp` only.
- Releases: `../hack/daily/` (`release-sumatra-mac.ts`, `release-sumatra-linux.ts`); Linux packages via `.github/workflows/ng-linux-release.yml` and `cmd/ng-{deb,rpm,tar,arch,appimage}.ts`. Desktop assets: `src/ng/linux/` (`cmd/update-linux-icons.ts`).
- macOS crash reports go to `crashinfo/sumatrapdfcrash.txt` in app data and upload on next launch (not under ASan or `-for-testing`). Symbolicate with `bun cmd/sumatra-mac-crashes.ts` from `../hack/daily`.
- GPUI: include `gui/GpuiBridge.h` first; convert strings with `GStrL`, `ToGpui`, `FromGpui`, `GpuiDup`. Examples: `bun cmd/ng-update-gpui.ts -examples`. To update, publish gpui-kit-cpp main, run `bun cmd/update-dist.ts` there and vendor with `bun cmd/ng-update-gpui.ts` (`-commit <sha>` pins).

## Measuring

`CmdMeasure` (View menu) opens the Measure window with orig's tools, rows and
strings: Length, Rectangular area, Radius, Guide line and Calibrate, snapping to
the page's vector lines, Clear, Reset scale and a calibration saved per file.
The model, label text and expression evaluator are shared with orig
(`src/shared/MeasurementToolbarCommon.cpp`); `src/ng/MeasurementToolbar.cpp`
is the GPUI window and the canvas drawing. `TestMeasurement` drives it as in
orig. Differences: on macOS `Cmd + click` deletes a measurement (Command
stands in for Ctrl on the canvas); the window can be dragged wider; a length's
label sits just above its line, since GPUI's line box is taller than orig's.
Wasm has no tool windows, so the command is hidden there.

## PDF scripts

`CmdRunPDFScript` uses a GPUI dialog and runs the same MuPDF JavaScript
engine as `SumatraPDF run` in a child process. Arguments, bundled examples
and output capture match the original. WebAssembly has no child processes,
so the command is unavailable there.

## Caption overlay

On Windows, `CmdToggleCaption` (`Shift + F8`) hides the caption and reveals
it over the document while the pointer is near the top edge. Other platforms
keep their native caption: GPUI's client caption currently supports Windows.

## Keyboard shortcuts

`src/shared/Accelerators.cpp` holds the Windows defaults and a per-platform
layer over them. Shortcut strings in the settings take `Cmd` (also `Command`,
`Super`, `Meta`) off Windows: Command on macOS, Super on Linux.

macOS: `Ctrl` in a default becomes `Cmd`, except for switching tabs
(`Ctrl + Tab`, `Ctrl + Page Up / Down`). `Alt + Left / Right`, `Ctrl + F4` and
`Ctrl + Insert` are dropped. These differ or are added:

| Shortcut              | Command             | Windows default         |
| --------------------- | ------------------- | ----------------------- |
| `Cmd + G`             | Find next           | `F3`                    |
| `Cmd + Shift + G`     | Find previous       | `Shift + F3`            |
| `Cmd + Alt + G`       | Go to page          | `Ctrl + G`              |
| `Cmd + ,`             | Settings            | none                    |
| `Cmd + I`             | Properties          | `Ctrl + D`              |
| `Cmd + D`             | Add favorite        | `Ctrl + B`              |
| `Cmd + ?`             | Manual              | `F1`                    |
| `Cmd + 0`             | Actual size         | `Ctrl + 1`              |
| `Cmd + 9`             | Fit page            | `Ctrl + 0`              |
| `Ctrl + Cmd + F`      | Fullscreen          | `F11`                   |
| `Cmd + Shift + F`     | Presentation        | `F5`                    |
| `Ctrl + Cmd + S`      | Bookmarks sidebar   | `F12`                   |
| `Cmd + Alt + T`       | Toolbar             | `F8`                    |
| `Cmd + {` / `Cmd + }` | Previous / next tab | `Ctrl + Page Up / Down` |
| `Cmd + [` / `Cmd + ]` | Back / forward      | `Alt + Left / Right`    |
| `Cmd + Up` / `Down`   | First / last page   | `Home` / `End`          |
| `Alt + Up` / `Down`   | Page up / down      | `Ctrl + Up / Down`      |
| `Cmd + Backspace`     | Delete annotation   | `Ctrl + Delete`         |

The Windows default keeps working where its key is still free (`F3`, `F11`,
`Cmd + B`, `Cmd + 1`). Shortcuts are shown as the menu bar writes them (`⇧⌘G`).

Linux: the Windows defaults already follow GNOME and KDE; `Ctrl + ,` opens
Settings.

Ng scripts use the `cmd/ng-` prefix, with build helpers under `cmd/helper/ng-`.
Use `ng-gen-commands.ts` and `ng-gen-settings.ts` for ng generated headers;
the original generators still write the original app's files. Format ng
C/C++ with `bun cmd/format.ts`, which formats the original app too. Embedded byte arrays are generated and
ignored; shared sources and headers are staged under each build's
`generated/shared/` so their includes use ng headers. To diverge a shared file,
copy it into `src/ng` and remove it from `ng-shared.ts`, then update its target.
Translation staging lives in `.work/ng`. The manual uses the same
website checkout and `.work/docs` staging as the original app.

Daily CI builds ng on Windows, macOS and Linux, and Wasm on Linux. The jobs
run base unit tests and upload binaries; Linux also checks rendering and
printing. MinGW and Wine builds are retired.
