/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#if OS_DARWIN
#include <mach-o/dyld.h>
#include <sys/mount.h>
#elif OS_LINUX
#include <linux/magic.h>
#include <sys/vfs.h>
// kernel headers before 6.x (Ubuntu 22.04) lack these
#ifndef CIFS_SUPER_MAGIC
#define CIFS_SUPER_MAGIC 0xFF534D42
#endif
#ifndef SMB2_SUPER_MAGIC
#define SMB2_SUPER_MAGIC 0xFE534D42
#endif
#ifndef CEPH_SUPER_MAGIC
#define CEPH_SUPER_MAGIC 0x00C36400
#endif
#ifndef FUSE_SUPER_MAGIC
#define FUSE_SUPER_MAGIC 0x65735546
#endif
#endif

#include "base/UITask.h"
#include "base/File.h"

static bool StatPath(Str path, struct stat& st) {
    if (len(path) == 0) {
        return false;
    }
    return stat(CStrTemp(path), &st) == 0;
}

static FILETIME FileTimeFromTimespec(time_t sec, long nsec) {
    u64 ticks = kFileTimeUnixEpoch + ((u64)sec * kFileTimeTicksPerSec) + (u64)nsec / 100;
    return FileTimeFromU64(ticks);
}

#if defined(__APPLE__)
static timespec StatAccessTime(const struct stat& st) {
    return st.st_atimespec;
}

static timespec StatModificationTime(const struct stat& st) {
    return st.st_mtimespec;
}
#else
static timespec StatAccessTime(const struct stat& st) {
    return st.st_atim;
}

static timespec StatModificationTime(const struct stat& st) {
    return st.st_mtim;
}
#endif

static FILETIME FileTimeFromTimespec(timespec ts) {
    return FileTimeFromTimespec(ts.tv_sec, ts.tv_nsec);
}

static timespec TimespecFromFileTime(FILETIME ft) {
    u64 ticks = FileTimeToU64(ft);
    if (ticks < kFileTimeUnixEpoch) {
        return {};
    }
    u64 unixTicks = ticks - kFileTimeUnixEpoch;
    timespec ts;
    ts.tv_sec = (time_t)(unixTicks / kFileTimeTicksPerSec);
    ts.tv_nsec = (long)((unixTicks % kFileTimeTicksPerSec) * 100);
    return ts;
}

namespace path {

Type GetType(Str path) {
    struct stat st;
    if (!StatPath(path, st)) {
        return Type::None;
    }
    if (S_ISDIR(st.st_mode)) {
        return Type::Dir;
    }
    return Type::File;
}

bool IsDirectory(Str path) {
    struct stat st;
    return StatPath(path, st) && S_ISDIR(st.st_mode);
}

// No cache on non-Windows — same as an uncached attribute query.
// Like GetFileAttributesW: returns attributes or INVALID_FILE_ATTRIBUTES.
// On Windows, network-drive path results are cached for 1 hour (shared with
// GetCachedAttributesEx). Offline non-fixed drives (mapped/UNC/removable) are
// also remembered for ~4 minutes so later queries fail fast.
// Non-Windows: no cache (same as an uncached attribute query).
DWORD GetCachedAttributes(Str path) {
    return file::GetAttributes(path);
}

TempStr NormalizeTemp(Str path) {
    char resolved[PATH_MAX];
    if (realpath(CStrTemp(path), resolved)) {
        return str::DupTemp(Str(resolved));
    }
    if (IsAbsolute(path)) {
        return str::DupTemp(path);
    }
    char cwd[PATH_MAX];
    if (!getcwd(cwd, sizeof(cwd))) {
        return str::DupTemp(path);
    }
    return path::JoinTemp(Str(cwd), path);
}

TempStr ShortPathTemp(Str path) {
    return NormalizeTemp(path);
}

bool IsSame(Str path1, Str path2) {
    if (str::IsNull(path1) || str::IsNull(path2)) {
        return false;
    }
    if (str::Eq(path1, path2)) {
        return true;
    }
    // different file names are different files, without a stat of each:
    // callers compare one path to every open tab (#6669). A symlinked folder
    // still matches below; only a hard link under another name is missed.
    // Ignoring case: macOS volumes usually do; on Linux stat decides.
    if (!str::EqI(GetBaseNameTemp(path1), GetBaseNameTemp(path2))) {
        return false;
    }

    struct stat st1;
    struct stat st2;
    if (StatPath(path1, st1) && StatPath(path2, st2)) {
        return st1.st_dev == st2.st_dev && st1.st_ino == st2.st_ino;
    }

    TempStr npath1 = NormalizeTemp(path1);
    TempStr npath2 = NormalizeTemp(path2);
    return npath1 && str::Eq(npath1, npath2);
}

bool HasVariableDriveLetter(Str /*path*/) {
    return false;
}

#if !OS_WASM
static bool StatFileSystem(Str path, struct statfs& fs) {
    if (len(path) == 0) {
        return false;
    }
    TempStr current = path::NormalizeTemp(path);
    for (;;) {
        if (statfs(CStrTemp(current), &fs) == 0) {
            return true;
        }
        TempStr parent = path::GetDirTemp(current);
        if (len(parent) == 0 || str::Eq(parent, current)) {
            return false;
        }
        current = parent;
    }
}
#endif

bool IsOnNetworkDrive(Str path) {
#if OS_WASM
    (void)path;
    return false;
#else
    struct statfs fs{};
    if (!StatFileSystem(path, fs)) {
        return false;
    }
#if OS_DARWIN
    return (fs.f_flags & MNT_LOCAL) == 0;
#else
    switch ((unsigned long)fs.f_type) {
        case NFS_SUPER_MAGIC:
        case SMB_SUPER_MAGIC:
        case CIFS_SUPER_MAGIC:
        case SMB2_SUPER_MAGIC:
        case CODA_SUPER_MAGIC:
        case NCP_SUPER_MAGIC:
        case AFS_SUPER_MAGIC:
        case AFS_FS_MAGIC:
        case CEPH_SUPER_MAGIC:
        case V9FS_MAGIC:
        case FUSE_SUPER_MAGIC:
            return true;
        default:
            return false;
    }
#endif
#endif
}

bool IsCloudPlaceholder(Str /*path*/) {
    return false;
}

// ng: for logs; only local / remote is known here
TempStr StorageInfoTemp(Str path) {
    return str::DupTemp(IsOnNetworkDrive(path) ? StrL("remote") : StrL("local"));
}

bool IsEphemeralHostFile(Str /*path*/) {
    return false;
}

// Is path inside a temporary folder ($TMPDIR, /tmp)? macOS gives /var/folders/...
// for $TMPDIR, which is /private/var/folders/... once resolved (#6437)
bool IsInTempDir(Str path) {
    if (len(path) == 0) {
        return false;
    }
    Str dirs[4] = {Str(getenv("TMPDIR")), StrL("/tmp/"), StrL("/private/tmp/"), {}};
    if (len(dirs[0]) > 0) {
        dirs[3] = str::JoinTemp(StrL("/private"), dirs[0]);
    }
    for (Str dir : dirs) {
        if (len(dir) == 0) {
            continue;
        }
        if (dir.s[len(dir) - 1] != '/') {
            dir = str::JoinTemp(dir, StrL("/"));
        }
        if (len(path) > len(dir) && str::StartsWith(path, dir)) {
            return true;
        }
    }
    return false;
}

bool IsOnFixedDrive(Str path) {
    return !IsOnNetworkDrive(path);
}

bool IsOnAvailableDrive(Str path) {
    if (len(path) == 0) {
        return false;
    }
    if (file::Exists(path) || dir::Exists(path)) {
        return true;
    }
    TempStr dir = path::GetDirTemp(path);
    if (len(dir) == 0 || str::Eq(dir, path)) {
        return false;
    }
    return dir::Exists(dir);
}

bool SupportsChangeNotifications(Str path) {
#if OS_LINUX
    return !IsOnNetworkDrive(path);
#else
    (void)path;
    return false;
#endif
}

bool IsAbsolute(Str path) {
    return path && IsSep(path.s[0]);
}

TempStr GetNonVirtualTemp(Str virtualPath) {
    return virtualPath;
}

} // namespace path

TempStr GetTempFilePathTemp(Str filePrefix) {
    const char* tmpDir = getenv("TMPDIR");
    if (!tmpDir || !tmpDir[0]) {
        tmpDir = "/tmp";
    }
    if (len(filePrefix) == 0) {
        return str::DupTemp(Str(tmpDir));
    }

    TempStr name = fmt("%sXXXXXX", filePrefix);
    TempStr path = path::JoinTemp(Str(tmpDir), name);
    char* pathZ = CStrTemp(path);
    int fd = mkstemp(pathZ);
    if (fd < 0) {
        return {};
    }
    close(fd);
    return Str(pathZ);
}

// Path of this process image (exe or DLL that contains this code).
// see File.h. An empty entry in $PATH means the current directory: skipped too
TempStr FindExeInPathEnvTemp(Str exeName) {
    const char* env = getenv("PATH");
    if (len(exeName) == 0 || !env) {
        return {};
    }
    StrVec dirs;
    Split(&dirs, Str(env), StrL(":"), true);
    for (Str dir : dirs) {
        if (!path::IsAbsolute(dir)) {
            continue;
        }
        TempStr exe = path::JoinTemp(dir, exeName);
        if (access(CStrTemp(exe), X_OK) == 0 && !dir::Exists(exe)) {
            return exe;
        }
    }
    return {};
}

TempStr GetSelfExePathTemp() {
#if OS_DARWIN
    char buf[PATH_MAX];
    uint32_t size = sizeof(buf);
    if (_NSGetExecutablePath(buf, &size) != 0) {
        return {};
    }
    char resolved[PATH_MAX];
    if (realpath(buf, resolved)) {
        return str::DupTemp(Str(resolved));
    }
    return str::DupTemp(Str(buf));
#else
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n < 0) {
        return {};
    }
    buf[n] = 0;
    return str::DupTemp(Str(buf));
#endif
}

namespace file {

FILE* OpenFILE(Str path) {
    ReportIf(len(path) == 0);
    if (len(path) == 0) {
        return nullptr;
    }
    return fopen(CStrTemp(path), "rb");
}

bool GetReadStamp(FILE* f, ReadStamp& stamp) {
    struct stat st;
    if (fstat(fileno(f), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
        return false;
    }
    stamp.size = st.st_size;
    stamp.mtime = FileTimeToU64(FileTimeFromTimespec(StatModificationTime(st)));
    stamp.device = (u64)st.st_dev;
    stamp.id = (u64)st.st_ino;
    return true;
}

// Opens path for reading and writing, creating it when createIfMissing.
FileHandle OpenReadWrite(Str path, bool createIfMissing) {
    int flags = O_RDWR | (createIfMissing ? O_CREAT : 0);
    return open(CStrTemp(path), flags, 0666);
}

void Close(FileHandle h) {
    if (h != kInvalidFileHandle) {
        close(h);
    }
}

// Moves the file position to the end and returns it, i.e. the current file
// size, or -1 on failure. That offset is where the next write lands.
i64 SeekEnd(FileHandle h) {
    off_t pos = lseek(h, 0, SEEK_END);
    if (pos < 0) {
        return -1;
    }
    return (i64)pos;
}

// Writes all of data at the current file position, looping over partial writes.
bool WriteAll(FileHandle h, Str data) {
    const char* d = data.s;
    size_t left = (size_t)data.len;
    while (left > 0) {
        ssize_t n = write(h, d, left);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (n == 0) {
            return false;
        }
        d += n;
        left -= (size_t)n;
    }
    return true;
}

bool Exists(Str path) {
    struct stat st;
    return StatPath(path, st) && S_ISREG(st.st_mode);
}

i64 GetSize(FileHandle h) {
    if (h == kInvalidFileHandle) {
        return -1;
    }
    struct stat st;
    if (fstat(h, &st) != 0 || S_ISDIR(st.st_mode)) {
        return -1;
    }
    return (i64)st.st_size;
}

i64 GetSize(Str path) {
    if (len(path) == 0) {
        return -1;
    }
    struct stat st;
    if (!StatPath(path, st) || S_ISDIR(st.st_mode)) {
        return -1;
    }
    return (i64)st.st_size;
}

// Maps the whole file at path into memory as a read-only view backed by the
// OS page cache. Unlike ReadFile() this doesn't allocate private memory for
// the file content: pages are faulted in from disk on first access and can
// be discarded by the OS under memory pressure. Caveat: if the backing file
// becomes unreadable while mapped (e.g. a network mount disconnects) or is
// truncated by another process, touching a mapped page raises SIGBUS instead
// of returning an error, so avoid mapping files on unreliable media.
bool MemoryMap(Str path, Mapping* res) {
    int fd = open(CStrTemp(path), O_RDONLY);
    if (fd < 0) {
        return false;
    }
    i64 size = GetSize(fd);
    if (size <= 0) {
        close(fd);
        return false;
    }
    void* data = mmap(nullptr, (size_t)size, PROT_READ, MAP_PRIVATE, fd, 0);
    // the mapping stays valid after the fd is closed
    close(fd);
    if (data == MAP_FAILED) {
        return false;
    }
    res->data = (u8*)data;
    res->size = size;
    return true;
}

void MemoryUnmap(Mapping* m) {
    if (m->data) {
        munmap(m->data, (size_t)m->size);
    }
    *m = {};
}

bool WriteFile(Str path, Str d) {
    int fd = open(CStrTemp(path), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) {
        return false;
    }
    AutoCall closeFile(close, fd);

    return WriteAll(fd, d);
}

bool Delete(Str path) {
    if (len(path) == 0) {
        return false;
    }
    if (unlink(CStrTemp(path)) == 0) {
        return true;
    }
    return errno == ENOENT;
}

bool DeleteFileToTrash(Str path) {
    return Delete(path);
}

bool Copy(Str dst, Str src, bool dontOverwrite) {
    return Copy(dst, src, dontOverwrite, {});
}

bool Copy(Str dst, Str src, bool dontOverwrite, const CopyProgressCb& cbProgress) {
    int srcFd = open(CStrTemp(src), O_RDONLY);
    if (srcFd < 0) {
        return false;
    }
    AutoCall closeSrc(close, srcFd);

    int flags = O_WRONLY | O_CREAT | O_TRUNC;
    if (dontOverwrite) {
        flags |= O_EXCL;
    }
    int dstFd = open(CStrTemp(dst), flags, 0666);
    if (dstFd < 0) {
        return false;
    }
    AutoCall closeDst(close, dstFd);

    i64 total = GetSize(src);
    i64 copied = 0;
    u8 buf[64 * 1024];
    for (;;) {
        ssize_t nRead = read(srcFd, buf, sizeof(buf));
        if (nRead < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (nRead == 0) {
            return true;
        }

        u8* p = buf;
        ssize_t left = nRead;
        while (left > 0) {
            ssize_t nWritten = write(dstFd, p, (size_t)left);
            if (nWritten < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return false;
            }
            p += nWritten;
            left -= nWritten;
        }

        copied += nRead;
        if (cbProgress.IsValid()) {
            CopyProgress progress{copied, total < 0 ? 0 : total};
            cbProgress.Call(&progress);
        }
    }
}

bool SetAccessTime(Str path, FILETIME accessTime) {
    struct stat st;
    if (!StatPath(path, st)) {
        return false;
    }
    timespec ts[2];
    ts[0] = TimespecFromFileTime(accessTime);
    ts[1] = StatModificationTime(st);
    return utimensat(AT_FDCWD, CStrTemp(path), ts, 0) == 0;
}

FILETIME GetModificationTime(Str path) {
    struct stat st;
    if (!StatPath(path, st)) {
        return {};
    }
    return FileTimeFromTimespec(StatModificationTime(st));
}

bool SetModificationTime(Str path, FILETIME lastMod) {
    struct stat st;
    if (!StatPath(path, st)) {
        return false;
    }
    timespec ts[2];
    ts[0] = StatAccessTime(st);
    ts[1] = TimespecFromFileTime(lastMod);
    return utimensat(AT_FDCWD, CStrTemp(path), ts, 0) == 0;
}

DWORD GetAttributes(Str path) {
    struct stat st;
    if (!StatPath(path, st)) {
        return (DWORD)-1;
    }
    return (DWORD)st.st_mode;
}

bool SetAttributes(Str path, DWORD attrs) {
    return chmod(CStrTemp(path), (mode_t)(attrs & 07777)) == 0;
}

int GetZoneIdentifier(Str /*path*/) {
    return URLZONE_INVALID;
}

bool SetZoneIdentifier(Str /*path*/, int /*zoneId*/) {
    return true;
}

bool DeleteZoneIdentifier(Str /*path*/) {
    return true;
}

bool Rename(Str newPath, Str oldPath) {
    if (len(newPath) == 0 || len(oldPath) == 0) {
        return false;
    }
    return rename(CStrTemp(oldPath), CStrTemp(newPath)) == 0;
}

// rename() already replaces an existing newPath, so this is Rename().
bool RenameReplace(Str newPath, Str oldPath) {
    return Rename(newPath, oldPath);
}

bool WriteFileAtomic(Str path, Str data) {
    if (len(path) == 0) {
        return false;
    }
    LOG_UI_BLOCKING_OP("file::WriteFileAtomic '%s'", path);
    u64 t0 = GetTickCount64();
    TempStr dir = path::GetDirTemp(path);
    char* tempPath = CStrTemp(path::JoinTemp(len(dir) ? dir : StrL("."), StrL(".tmp.XXXXXX")));
    int fd = mkstemp(tempPath);
    if (fd < 0) {
        return false;
    }
    // no fsync: it waits for the disk, see the Windows version
    bool ok = WriteAll(fd, data);
    ok = close(fd) == 0 && ok;
    u64 t1 = GetTickCount64();
    ok = ok && RenameReplace(path, Str(tempPath));
    u64 t2 = GetTickCount64();
    if (t2 - t0 > 500) {
        logf("WriteFileAtomic: %d ms for %d bytes: write %d, rename %d ms\n", (int)(t2 - t0), len(data), (int)(t1 - t0),
             (int)(t2 - t1));
    }
    if (ok) {
        return true;
    }
    unlink(tempPath);
    return false;
}

bool OverwriteAtomicRetry(Str dst, Str src, int retryCount, int retrySleepMs) {
    if (len(dst) == 0 || len(src) == 0) {
        return false;
    }

    TempStr dstDir = path::GetDirTemp(dst);
    TempStr dstName = path::GetBaseNameTemp(dst);
    TempStr tempTemplate = fmt("%s/.%s.tmp.XXXXXX", dstDir, dstName);
    char* tempPathZ = CStrTemp(tempTemplate);
    int tempFd = mkstemp(tempPathZ);
    if (tempFd < 0) {
        return false;
    }
    close(tempFd);

    TempStr tempPath = Str(tempPathZ);
    if (!Copy(tempPath, src, false)) {
        Delete(tempPath);
        return false;
    }

    retryCount = std::max(retryCount, 1);
    for (int i = 0; i < retryCount; i++) {
        if (rename(CStrTemp(tempPath), CStrTemp(dst)) == 0) {
            return true;
        }
        if (i + 1 < retryCount && retrySleepMs > 0) {
            usleep((useconds_t)retrySleepMs * 1000);
        }
    }

    Delete(tempPath);
    return false;
}

} // namespace file

namespace dir {

bool Exists(WStr dir) {
    TempStr dirUtf8 = ToUtf8Temp(dir);
    return Exists(dirUtf8);
}

bool Exists(Str dir) {
    struct stat st;
    return StatPath(dir, st) && S_ISDIR(st.st_mode);
}

bool Create(Str dir) {
    if (mkdir(CStrTemp(dir), 0777) == 0) {
        return true;
    }
    return errno == EEXIST && Exists(dir);
}

// Create dir and all missing parents (like mkdir -p).
bool CreateAll(Str dir, int* errOut) {
    if (errOut) {
        *errOut = 0;
    }
    if (len(dir) == 0) {
        return false;
    }
    if (Exists(dir)) {
        return true;
    }
    TempStr parent = path::GetDirTemp(dir);
    if (!str::Eq(parent, dir) && parent && !str::Eq(parent, StrL("."))) {
        if (!Exists(parent) && !CreateAll(parent, errOut)) {
            return false;
        }
    }
    if (Create(dir)) {
        return true;
    }
    if (errOut) {
        *errOut = errno;
    }
    return false;
}

// Deletes everything inside dir; also removes dir itself when removeDir.
// Continues past per-entry errors to match Windows DeleteDirContents.
static bool RemoveDirContentsZ(const char* dir, bool removeDir) {
    DIR* d = opendir(dir);
    if (!d) {
        return errno == ENOENT;
    }
    AutoCall closeDir(closedir, d);

    bool ok = true;
    for (;;) {
        errno = 0;
        dirent* ent = readdir(d);
        if (!ent) {
            break;
        }
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }

        TempStr child = path::JoinTemp(Str(dir), Str(ent->d_name));
        struct stat st;
        if (lstat(child.s, &st) != 0) {
            ok = false;
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            if (!RemoveDirContentsZ(child.s, true)) {
                ok = false;
            }
        } else if (unlink(child.s) != 0) {
            ok = false;
        }
    }
    if (errno != 0) {
        ok = false;
    }
    if (!removeDir) {
        return ok;
    }
    return rmdir(dir) == 0 && ok;
}

bool RemoveAll(Str dir) {
    if (!Exists(dir)) {
        return false;
    }
    return RemoveDirContentsZ(CStrTemp(dir), true);
}

// Delete everything inside dir but keep dir itself, so code that races with us
// still finds the directory there (see SaveThumbnail / dir::CreateAll).
bool Empty(Str dir) {
    if (!Exists(dir)) {
        return false;
    }
    return RemoveDirContentsZ(CStrTemp(dir), false);
}

bool HasWriteAccess(Str dir) {
    if (len(dir) == 0) {
        return false;
    }
    TempStr path = path::JoinTemp(dir, StrL("__sumatra_write_test__.tmp"));
    int fd = open(CStrTemp(path), O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0) {
        return false;
    }
    close(fd);
    unlink(CStrTemp(path));
    return true;
}

} // namespace dir

// $HOME; empty when unset
TempStr GetHomeDirTemp() {
    const char* home = getenv("HOME");
    if (!home || !home[0]) {
        return {};
    }
    return str::DupTemp(Str(home));
}

// Linux: XDG_DOWNLOAD_DIR="$HOME/Downloads" in ~/.config/user-dirs.dirs
static TempStr XdgDownloadDirTemp(Str home) {
    const char* configHome = getenv("XDG_CONFIG_HOME");
    TempStr config =
        configHome && configHome[0] ? str::DupTemp(Str(configHome)) : path::JoinTemp(home, StrL(".config"));
    Str data = file::ReadFile(path::JoinTemp(config, StrL("user-dirs.dirs")));
    TempStr res;
    StrVec lines;
    Split(&lines, data, StrL("\n"));
    for (int i = 0; i < len(lines); i++) {
        Str line = lines[i];
        Str prefix = StrL("XDG_DOWNLOAD_DIR=\"");
        // len check: the closing quote must not be the prefix's opening one
        if (len(line) <= len(prefix) || !str::StartsWith(line, prefix) || !str::EndsWith(line, StrL("\""))) {
            continue;
        }
        Str val = Str(line.s + len(prefix), len(line) - len(prefix) - 1);
        if (str::StartsWith(val, StrL("$HOME"))) {
            val = str::JoinTemp(home, Str(val.s + 5, len(val) - 5));
        }
        res = str::DupTemp(val);
        break;
    }
    str::Free(data);
    return res;
}

// the user's Downloads folder, where web browsers save files by default
TempStr GetDownloadsDirTemp() {
#if OS_WASM
    return str::DupTemp(StrL("/uploads"));
#else
    TempStr home = GetHomeDirTemp();
    if (len(home) == 0) {
        return {};
    }
#if !OS_DARWIN
    TempStr xdg = XdgDownloadDirTemp(home);
    if (len(xdg) > 0) {
        return xdg;
    }
#endif
    return path::JoinTemp(home, StrL("Downloads"));
#endif
}
