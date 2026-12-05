# SumatraPDF

- The original app is Win32 C++ in `src/`. SumatraPDF ng (`src/ng/`, see its README) targets macOS, Linux and Wasm, with a Windows build for testing and comparison.
- Use the string, container and helper types in `src/base/`. Write helper scripts, including temporary ones, in Bun TypeScript.
- Dependencies live in `ext/`. Record each change to `ext/mupdf` as one patch per logical change in `ext/patches/` (see its README). Our own files compiled into MuPDF go in `src/mupdf/`. Keep vendor edits minimal, in local style.

## Checks

`tests/lint-repo-rules.ts` and `cmd/check-clean.ts` (generated code and formatting) enforce most conventions and say how to fix a failure. Run both before you finish. Check commit messages with `bun cmd/lint-commit-msg.ts`.

## Build and run

- `bun cmd/build.ts -dbg` builds `out/dbg64/SumatraPDF.exe` (`-help` for `-rel`, `-asan`, ...). Ng: `bun cmd/ng-build.ts -dbg`.
- Always pass `-for-testing` for ad-hoc launches: it isolates the instance and settings and skips session restore. Ng `-run` saves settings unless you pass `-- -for-testing`.
- Unit tests: `bun cmd/run-unit-tests.ts -dbg`; ng: `bun cmd/ng-build.ts -dbg test_util -run -- -for-ai`.

## Code

- Keep changes focused. Early returns, blank lines between logical blocks, short function names, enum parameters instead of booleans. Name meaningful constants and all spec-defined values.
- Keep low-level I/O in its own layer; each layer calls only the one below it.
- Comments are rare, one or two lines, explaining what and why. Function comments go at the `.cpp` definition.
- `StrL`/`WStrL` for literals, `Str`/`WStr` for runtime strings, `len(x)` for lengths. `Str` views may lack a NUL: use `CStrTemp`/`CWStrTemp` for C and Win32 APIs. Keep stable storage for anything that outlives the temp arena.
- `fmt()`/`logf()` take a C format and typed args: `fmt(Tr("page %d").s, n)`, `Str` objects for `%s`, literals wrapped in `StrL`. Format before passing text to `str::Builder::Append`.

## Tests and bug fixes

- Before fixing a bug, find its repro in `C:\Users\kjk\OneDrive\!sumatra\bugs\` (save new ones as `bug-<number>...`), write `tests/issue-<number>.ts` and watch it fail, then pass.
- Run focused checks only (`bun tests/issue-<number>.ts`, related tests in `tests/`). Run full suites only when asked. For a flaky test, compare repeated standalone runs on a clean tree and with the change; never skip tests. After fixing one, move its entry just below `issue-5978` in `tests/run-almost-all.ts`.
- Reuse `tests/util.ts` (`EXE`, `buildApp`, `runStandalone`, `tmpPath`, `cmdId`), `tests/control.ts` (`-dbg-control <pipe>`; call `setNotificationsEnabled(false)` before sampling pixels) and `tests/winapi.ts` / `tests/win-automation.ts`. This machine drops `SendInput` and has no interactive desktop: post window messages.
- When an optional external tool is missing, print install instructions and skip that check. If a test can't run on the hosted CI runner, give the reason in `excludedTests` in `tests/run-github-ci.ts`.

## Generated code and docs

- Settings: `cmd/gen-settings.ts` and `cmd/ng-gen-settings.ts` (`.enum([...])`, `.emptyMeans("...")`). Commands: append to `cmd/gen-commands.ts`. Flags: `cmd/gen-flags.ts`, handled in `src/shared/Flags.cpp`. Then run `bun cmd/gen-code.ts`.
- User docs live in `../hack/webapps/sumatra-website/www/docs` (follow `docs/writing-docs.md`). Document new commands in `Commands.md` and flags in `Command-line-arguments.md`, and add them to the next `Version-history.md` section, which describes user-visible changes in prose, not bug fixes.

## Ng

- Use GPUI for all UI, matching the original app's UI and behavior; document unavoidable differences. Keep engines, settings format, shortcut syntax and commands aligned. Gate platform code with `*_win.cpp` / `*_posix.cpp` / `*_wasm.cpp` and `OS_WIN` / `OS_POSIX` / `OS_WASM`.
- Identical sources are shared through `cmd/helper/ng-shared.ts`; never edit the staged copies under `out/`. Put code common to differing files in `src/shared/FooCommon.cpp` with app callbacks declared in `FooCommon.h`.
- GPUI framework code lives in `../gpui-kit-cpp/src/gpui/`; never edit `ext/gpui`. APIs are in `ext/gpui/gpui.h`.
