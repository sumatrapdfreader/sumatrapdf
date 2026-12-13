# SumatraPDF

- Build: `bun cmd/build.ts -dbg` (`out/dbg64/SumatraPDF.exe`). Launch it with `-for-testing` for ad-hoc runs: it isolates settings and skips session restore.
- Tests: `bun tests/<name>.ts`; unit tests: `bun cmd/run-unit-tests.ts -dbg`. Bug repros live in `C:\Users\kjk\OneDrive\!sumatra\bugs\`.
- Before finishing, run `bun tests/lint-repo-rules.ts` and `bun cmd/check-clean.ts`. Check commit messages with `bun cmd/lint-commit-msg.ts`. Commit only when asked. A commit that fixes a bug ends its subject with `(fixed #<issue-no>)`.
- Ng (`src/ng/`: macOS, Linux, Wasm) builds with `bun cmd/ng-build.ts -dbg`; see `src/ng/README.md`. Its UI uses GPUI and matches the original app. Edit the framework in `../gpui-kit-cpp/src/gpui/`, never `ext/gpui`.
- Record each change to `ext/mupdf` as a patch in `ext/patches/` (see its README). Our own MuPDF files go in `src/mupdf/`.
- User docs live in `../hack/webapps/sumatra-website/www/docs` (`docs/writing-docs.md`). Document new commands and flags there and in the next `Version-history.md` section.
