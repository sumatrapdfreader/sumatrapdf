# Distributing SumatraPDF ng for Linux

Status (2026-12-07): in progress. Decisions: x86_64 only for now (no arm64),
keep the portable .tar.xz, defer the GPG signing key and with it the APT / DNF
repositories, defer Flathub.

## What already existed

- `.github/workflows/ng-linux-release.yml` builds, in a container per distro
  (`cmd/ng-linux-ci.sh`): a .deb per Ubuntu 22.04 / 24.04 / 26.04 and
  Debian 12 / 13, an .rpm per Fedora 44 / 45, an Arch package and a portable
  .tar.xz (built on Ubuntu 22.04, libstdc++ static), with .debug symbols.
  Packaging: `cmd/ng-deb.ts`, `ng-rpm.ts`, `ng-arch.ts`, `ng-tar.ts`, shared
  install tree in `cmd/helper/ng-linux-pkg.ts`.
- `../hack/daily/release-sumatra-linux.ts` starts the workflow,
  downloads the artifacts and uploads them to R2:
  `software/sumatrapdfng/linux/<ver>/...`, an `index.html` listing them, a
  manifest (sizes, sha256) and `update-check.txt`.
- The website serves `/update-check-ng-linux.txt` and `/dlng/linux/<ver>/...`.
- ng's update check on Linux opens the package for its distro
  (`Package-<os-release ID><VERSION_ID>-<arch>`) or the build's list in the
  browser. Nothing installs.

## Plan

### 1. Build: x86_64 only, AppImage, ISA check

- `ng-linux-release.yml`: drop the `ubuntu-24.04-arm` runner. Add
  `{ image: "ubuntu:22.04", fmt: appimage }`.
- `cmd/ng-appimage.ts`: the release built like the .tar.xz (static libstdc++,
  libgcc and libcrypto, Ubuntu 22.04's glibc), the install tree staged as an AppDir
  (`usr/...` plus `AppRun`, the .desktop file and icon at the top), packed with
  a pinned `appimagetool` and type 2 runtime (downloaded, sha256 checked; run
  with `APPIMAGE_EXTRACT_AND_RUN=1`: no FUSE in a container).
  Output: `SumatraPDF-<ver>-x86_64.AppImage` and its `.debug`.
  X11, cairo, pango and curl stay shared. PDF signatures use a private copy
  of libcrypto so they work on systems without OpenSSL 3.
  For local builds, check `pkg-config --static --libs libcrypto` for extra
  dependencies. Ubuntu 26.04 needs `libjitterentropy3-dev`, `zlib1g-dev` and
  `libzstd-dev` in addition to `libssl-dev`.
- `cmd/ng-linux-ci.sh`: after packaging, fail if the binary's ELF note needs
  more than x86-64 baseline (`readelf -n`), as linux-daily does.

### 2. Each package says what it is

Every package installs `usr/share/sumatrapdf/package.txt`:

```
Kind: deb
Key: ubuntu24.04-x86_64
```

Kind is `deb`, `rpm`, `arch`, `appimage`, `tar` or `aur`. Key names the
build in the update info: `<distro><version>-<arch>` for deb / rpm (the
container's os-release), `arch-x86_64`, `appimage-x86_64`, `tar-x86_64`.
The app finds it next to its executable: `<dir of realpath(/proc/self/exe)>/../share/sumatrapdf/package.txt`, which works for
an installed package, an AppImage (inside its mount) and an unpacked .tar.xz.
No file: a build from source; the app keeps today's os-release guess.

This replaces guessing from os-release, which fails on derivatives (Linux
Mint has `ID=linuxmint` but runs the Ubuntu .deb).

### 3. Update info: a url and a sha256 per package

`release-sumatra-linux.ts` writes, for every package:

```
[SumatraPDF]
Latest: 26.12.08
BuiltOn: 2026-12-08
DownloadPage: https://www.sumatrapdfreader.org/linux/download-free-pdf-viewer
Package-ubuntu24.04-x86_64: https://www.sumatrapdfreader.org/dlng/linux/26.12.08/sumatrapdf_26.12.08~ubuntu24.04_amd64.deb
Package-ubuntu24.04-x86_64-Sha256: <hex>
Package-appimage-x86_64: https://www.sumatrapdfreader.org/dlng/linux/26.12.08/SumatraPDF-26.12.08-x86_64.AppImage
Package-appimage-x86_64-Sha256: <hex>
Package-tar-x86_64: ...
...
```

The app's update check already fetches this over TLS from our host; the
sha256 ties the download to it (no GPG key yet).

### 4. In-app update (`src/ng/UpdateSelf_linux.cpp`)

When an update is offered, the app reads `package.txt` and the update info:

| Kind | "Update" does |
|---|---|
| appimage | download the new AppImage next to `$APPIMAGE` (same directory, so the swap is a rename), check sha256, chmod 755, rename over `$APPIMAGE`, start a relauncher, exit. The relauncher (`/bin/sh` in its own session, as on mac) waits for us to exit, then runs the new AppImage. Not writable: open the download in the browser. |
| deb / rpm / arch | download the package into a private temp dir (mkdtemp, 0700), check sha256, then run `pkexec apt-get install -y <file>` / `pkexec dnf install -y <file>` / `pkexec pacman -U --noconfirm <file>` on a worker thread while the app keeps running. pkexec shows the desktop's password prompt. Success: relaunch as above. Cancelled (pkexec 126 / 127) or failed: a notification, and the package opens in the browser. No pkexec: the browser. |
| tar, aur, unknown | the browser: the package for this build, else the Linux download page. aur opens the AUR page. |

### 5. Website (`../hack/webapps/sumatra-website`)

- `/linux/download-free-pdf-viewer` (`server/linux_download.go` +
  `www/templates/linux-download-free-pdf-viewer.tmpl.html`), from the Linux
  update info and the build's manifest (sizes): AppImage as the "any
  distribution" choice, .deb per Ubuntu / Debian release (Linux Mint and
  other derivatives: the Ubuntu release they're based on), .rpm per Fedora,
  Arch (AUR, or the package), .tar.xz; each with its install command.
- The home page's download button and the OS notices send Linux browsers
  there.
- Fix the FAQ in `free-pdf-reader.tmpl.html` (its JSON-LD says there's no Mac
  or Linux version).
- `www/docs/Install-on-Linux.md`: per distro, how updates work, where the
  settings are, uninstalling.

### 6. AUR

`release-sumatra-linux.ts -aur` writes `PKGBUILD` and `.SRCINFO` of a
`sumatrapdf-bin` package that installs the .tar.xz (with
`package.txt` saying `Kind: aur`) and pushes them to
`ssh://aur@aur.archlinux.org/sumatrapdf-bin.git`. Needs an AUR account with
an ssh key (one-time, by hand).

### Deferred

- **APT / DNF repositories** (needs a GPG signing key): sign the repo
  indexes, the packages add `/etc/apt/sources.list.d/sumatrapdf.sources` /
  `/etc/yum.repos.d/sumatrapdf.repo` and the key, and the system's updater
  updates SumatraPDF. The in-app update then only needs to point at it.
- **Flathub**: the sandbox needs work for inverse search (starting an editor),
  opening sibling files and printing.
- **arm64**: add the `ubuntu-24.04-arm` runner back; everything else is
  per-arch already.
- **Older glibc** for AppImage / .tar.xz (RHEL 9 has 2.34, we need 2.35):
  build them on AlmaLinux 8 with a gcc toolset if someone asks.
