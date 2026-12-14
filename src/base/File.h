/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

void WriteStdout(Str data);
void WriteStdoutLn(Str data);

#if OS_WIN
#define kPathSep "\\"
constexpr char kPathSepChar = '\\';
constexpr const WCHAR* kPathSepWStr = L"\\";
constexpr WCHAR kPathSepWChar = L'\\';
#else
#define kPathSep "/"
constexpr char kPathSepChar = '/';
constexpr const WCHAR* kPathSepWStr = L"/";
constexpr WCHAR kPathSepWChar = L'/';
#endif

namespace path {

bool IsSep(char c);

TempStr GetExtTemp(Str path);
TempStr GetBaseNameTemp(Str path);
TempStr GetPathNoExtTemp(Str path);

TempStr GetDirTemp(Str path);
TempWStr GetDirTemp(WStr path);

TempStr GetNonVirtualTemp(Str virtualPath);

Str Join(Arena* a, Str dir, Str name);
Str Join(Str dir, Str name);
WStr Join(WStr dir, WStr name, WStr name2 = WStr());
TempStr JoinTemp(Str dir, Str name, Str name2 = Str());
TempWStr JoinTemp(WStr dir, WStr name, WStr name2 = WStr());

bool IsDirectory(Str path);

DWORD GetCachedAttributes(Str path);
#if OS_WIN
bool GetCachedAttributesEx(Str path, WIN32_FILE_ATTRIBUTE_DATA* out);
#endif

TempStr NormalizeTemp(Str path);
TempStr ToOSTemp(Str path);

TempStr ShortPathTemp(Str path);
bool IsSame(Str path1, Str path2);
bool HasVariableDriveLetter(Str path);
bool IsOnFixedDrive(Str path);
bool IsOnNetworkDrive(Str path);
bool IsOnAvailableDrive(Str path);
bool IsCloudPlaceholder(Str path);
TempStr StorageInfoTemp(Str path);
bool IsEphemeralHostFile(Str path);
bool IsInTempDir(Str path);
bool SupportsChangeNotifications(Str path);
bool IsAbsolute(Str path);
bool IsInDir(Str path, Str dir);

bool IsWslUnc(Str path);
bool IsWslMount(Str path);
TempStr WslUncToUnixTemp(Str path);
TempStr WindowsToWslMountTemp(Str path);

bool Match(Str path, Str filter);

enum Type {
    None, // path doesn't exist
    File,
    Dir,
};
Type GetType(Str path);

} // namespace path

TempStr GetTempFilePathTemp(Str filePrefix = Str());
TempStr GetSelfExePathTemp();
// The first exeName (with its extension: "dvipdfmx.exe") in a %PATH% directory.
// Only absolute directories count, and never the current directory or the app's
// folder: the current directory can be the folder of a document that was just
// double-clicked, where a planted exe would run (unlike SearchPathW(nullptr)).
TempStr FindExeInPathEnvTemp(Str exeName);
#if OS_WIN
// initialCch is only a starting guess; the buffer grows until the path fits.
// Tests pass a tiny value to exercise that.
TempWStr GetModulePathTemp(HMODULE mod, int initialCch);
#endif
TempStr GetSelfExeDirTemp();
TempStr GetPathInExeDirTemp(Str fileName = Str());
TempStr MakeUniqueFilePathTemp(Str path);

namespace file {

#if OS_WIN
using FileHandle = HANDLE;
inline const FileHandle kInvalidFileHandle = INVALID_HANDLE_VALUE;
#else
using FileHandle = int;
constexpr FileHandle kInvalidFileHandle = -1;
#endif

bool Exists(Str path);

FILE* OpenFILE(Str path);

struct ReadStamp {
    i64 size = 0;
    u64 mtime = 0;
    u64 device = 0;
    u64 id = 0;
    bool operator==(const ReadStamp&) const = default;
};

bool GetReadStamp(FILE*, ReadStamp&);
bool ReadStampMatchesPath(Str path, const ReadStamp&);

// handle-based i/o, for files kept open across many reads / appends
FileHandle OpenReadWrite(Str path, bool createIfMissing);
void Close(FileHandle);
i64 SeekEnd(FileHandle);
bool WriteAll(FileHandle, Str data);

Str ReadFileWithArena(Str path, Arena*);
Str ReadFile(Str path);
int ReadN(Str path, u8* buf, size_t toRead);
bool WriteFile(Str path, Str);
bool WriteFileAtomic(Str path, Str data);

i64 GetSize(Str path);

// read-only memory-mapped view of an entire file
struct Mapping {
    u8* data = nullptr;
    i64 size = 0;
    FileHandle hFile = kInvalidFileHandle;
    void* hMapping = nullptr;
};
bool MemoryMap(Str path, Mapping*);
void MemoryUnmap(Mapping*);
bool Delete(Str path);
bool DeleteFileToTrash(Str path);

FILETIME GetModificationTime(Str path);

bool SetModificationTime(Str path, FILETIME lastMod);

DWORD GetAttributes(Str path);
bool SetAttributes(Str path, DWORD attrs);

bool StartsWith(Str path, Str s);

int GetZoneIdentifier(Str path);
bool SetZoneIdentifier(Str path, int zoneId = URLZONE_INTERNET);
bool DeleteZoneIdentifier(Str path);

// Progress reported by Copy(). bytesTotal == 0 means "total not known".
struct CopyProgress {
    i64 bytesCopied;
    i64 bytesTotal;
};
using CopyProgressCb = Func1<CopyProgress*>;

bool Copy(Str dst, Str src, bool dontOverwrite);
bool Copy(Str dst, Str src, bool dontOverwrite, const CopyProgressCb& cbProgress);
bool Rename(Str newPath, Str oldPath);
bool RenameReplace(Str newPath, Str oldPath);
bool OverwriteAtomicRetry(Str dst, Str src, int retryCount, int retrySleepMs);

bool SetAccessTime(Str path, FILETIME accessTime);

} // namespace file

namespace dir {

bool Exists(WStr dir);
bool Exists(Str dir);

bool Create(Str dir);
bool CreateForFile(Str path, int* errOut = nullptr);
bool CreateAll(Str dir, int* errOut = nullptr);
bool RemoveAll(Str dir);
bool Empty(Str dir);
bool HasWriteAccess(Str dir);

} // namespace dir

bool FileSystemEntryExists(Str s);
TempStr GetDownloadsDirTemp();
TempStr GetHomeDirTemp();

bool FileTimeEq(const FILETIME& a, const FILETIME& b);
int FileTimeDiffInSecs(const FILETIME& ft1, const FILETIME& ft2);
