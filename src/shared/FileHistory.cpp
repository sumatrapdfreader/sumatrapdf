/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
License: GPLv3 */

#include "base/Base.h"
#include "base/File.h"
#include "base/Pixmap.h"
#include "base/UITask.h"

#include "Settings.h"
#include "AppSettings.h"
#include "FileHistory.h"
#include "DocController.h"
#include "DocProperties.h"

void DeleteThumbnailForFile(Str path);
void HomePageInvalidateLayoutCache();

// maximum number of files to remember in total
// (to keep the settings file within reasonable bounds)
constexpr int kFileHistoryMaxFiles = 1000;

// maximum number of most frequently used files that will be shown on the
// Frequent Read list (space permitting)
constexpr int kFileHistoryMaxFrequent = 1000;

// owned by gSettings->fileStates
static Vec<FileState*>* gStates;

Vec<FileState*>* FileHistoryStates() {
    return gStates;
}

void FileHistorySetStates(Vec<FileState*>* states) {
    gStates = states;
}

void FileHistoryAppend(FileState* fs) {
    ReportIf(len(fs->filePath) == 0);
    VecAppend(*gStates, fs);
}

// the home page layout cache holds raw FileState* from this list, so it has to
// be dropped whenever an entry leaves it (the caller usually frees the
// FileState right after; crash 8c7b045cb). It is rebuilt on the next paint
void FileHistoryRemove(FileState* fs) {
    HomePageInvalidateLayoutCache();
    VecRemove(*gStates, fs);
}

// Files with favorites stay. favoritesOnly: nothing else is remembered about
// them, and they're hidden (isMissing) until opened again.
void FileHistoryClear(bool favoritesOnly) {
    if (!gStates) {
        return;
    }
    HomePageInvalidateLayoutCache();
    int kept = 0;
    for (FileState* fs : *gStates) {
        if (len(*fs->favorites) == 0) {
            DeleteFileState(fs);
            continue;
        }
        if (favoritesOnly) {
            FileState* fresh = NewFileState(fs->filePath);
            std::swap(fresh->favorites, fs->favorites);
            fresh->useDefaultState = true;
            fresh->isMissing = true;
            DeleteFileState(fs);
            fs = fresh;
        }
        fs->openCount = 0;
        fs->lastClosedTime = {};
        (*gStates)[kept++] = fs;
    }
    VecResize(*gStates, kept);
}

FileState* FileHistoryGet(int index) {
    if (index < 0 || index >= len(*gStates)) {
        return nullptr;
    }
    return (*gStates)[index];
}

FileState* FileHistoryFindByPath(Str filePath) {
    int n = len(*gStates);
    for (int i = n - 1; i >= 0; i--) {
        FileState* fs = (*gStates)[i];
        if (str::EqI(fs->filePath, filePath)) {
            return fs;
        }
    }
    return nullptr;
}

FileState* FileHistoryMarkFileLoaded(Str filePath, DocController* ctrl) {
    ReportIf(len(filePath) == 0);
    // if a history entry with the same name already exists,
    // then reuse it. That way we don't have duplicates and
    // the file moves to the front of the list
    FileState* fs = FileHistoryFindByPath(filePath);
    if (!fs) {
        fs = NewFileState(filePath);
        fs->useDefaultState = true;
    } else {
        VecRemove(*gStates, fs);
        fs->isMissing = false;
    }
    // Lazy session tabs keep their last metadata until the document loads.
    if (ctrl) {
        str::ReplaceWithCopy(&fs->docTitle, str::NormalizeWSTemp(ctrl->GetPropertyTemp(DocProp::Title)));
        str::ReplaceWithCopy(&fs->docAuthor, str::NormalizeWSTemp(ctrl->GetPropertyTemp(DocProp::Author)));
    }
    VecInsertAt(*gStates, 0, fs);
    if (fs->openCount < INT_MAX) {
        fs->openCount++;
    }
    return fs;
}

// for HomePageSortBy = closed
void FileHistoryMarkFileClosed(Str filePath) {
    if (!gStates || len(filePath) == 0) {
        return;
    }
    FileState* fs = FileHistoryFindByPath(filePath);
    if (!fs) {
        return;
    }
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    // closing a window closes its tabs within one clock tick: keep their order
    static u64 lastStamp = 0;
    u64 t = std::max(FileTimeToU64(now), lastStamp + 1);
    lastStamp = t;
    fs->lastClosedTime = FileTimeFromU64(t);
    HomePageInvalidateLayoutCache();
}

void FileHistoryDemote(Str filePath, bool hide) {
    ReportIf(len(filePath) == 0);
    // hiding or reordering the entry changes what the home page shows
    HomePageInvalidateLayoutCache();
    FileState* state = FileHistoryFindByPath(filePath);
    if (!state) {
        // keep a record so IsMissing can be persisted in settings (fixes #5585)
        state = NewFileState(filePath);
        VecAppend(*gStates, state);
    }
    // Demote failed entries without discarding their saved settings.
    int newIdx = hide ? INT_MAX : kFileHistoryMaxRecent - 1;
    int idx = VecFind(*gStates, state);
    if (idx < newIdx && state != VecLast(*gStates)) {
        VecRemove(*gStates, state);
        VecInsertAt(*gStates, std::min(newIdx, len(*gStates)), state);
    }
    // also delete the thumbnail and move the link towards the
    // back in the Frequently Read list
    FreePixmap(state->thumbnail);
    state->thumbnail = nullptr;
    state->openCount >>= 2;
    state->isMissing = hide;
    logf("MarkFileInexistent: '%s', isMissing: %d\n", filePath, (int)hide);
}

static int cmpRecentlyOpened(FileState* const* a, FileState* const* b) {
    FileState* dsA = *a;
    FileState* dsB = *b;
    // sort pinned documents before unpinned ones
    if (dsA->isPinned != dsB->isPinned) {
        return dsA->isPinned ? -1 : 1;
    }
    // sort pinned documents alphabetically
    if (dsA->isPinned) {
        return str::CmpNatural(path::GetBaseNameTemp(dsA->filePath), path::GetBaseNameTemp(dsB->filePath));
    }
    return (dsA->index > dsB->index) - (dsA->index < dsB->index);
}

static int cmpOpenCount(FileState* const* a, FileState* const* b) {
    FileState* dsA = *a;
    FileState* dsB = *b;
    if (!dsA->isPinned && !dsB->isPinned && dsA->openCount != dsB->openCount) {
        return dsB->openCount < dsA->openCount ? -1 : 1;
    }
    return cmpRecentlyOpened(a, b);
}

// the most recently closed first, then the never closed (e.g. still open, or
// from before 3.7) in recently opened order
static int cmpRecentlyClosed(FileState* const* a, FileState* const* b) {
    FileState* dsA = *a;
    FileState* dsB = *b;
    if (!dsA->isPinned && !dsB->isPinned) {
        u64 tA = FileTimeToU64(dsA->lastClosedTime);
        u64 tB = FileTimeToU64(dsB->lastClosedTime);
        if (tA != tB) {
            return tB < tA ? -1 : 1;
        }
    }
    return cmpRecentlyOpened(a, b);
}

// fills `list` with a shallow copy of the file history list (the states stay
// owned by the history), with all missing states filtered out, sorted by `cmp`
static void GetSortedStates(Vec<FileState*>& list, VecSortCmp<FileState*>::Fn cmp) {
    ReportIf(len(list) > 0);
    int i = 0;
    for (FileState* ds : *gStates) {
        ds->index = i++;
        if (!ds->isMissing || ds->isPinned) {
            VecAppend(list, ds);
        }
    }
    VecSort(list, cmp);
}

// sorted by open count (which has a pre-multiplied recency factor)
void FileHistoryGetFrequencyOrder(Vec<FileState*>& list) {
    GetSortedStates(list, cmpOpenCount);
}

void FileHistoryGetRecentlyOpenedOrder(Vec<FileState*>& list) {
    GetSortedStates(list, cmpRecentlyOpened);
}

HomePageSort GetHomePageSort() {
    if (!gSettings) {
        return HomePageSort::Opened;
    }
    if (str::EqI(gSettings->homePageSortBy, StrL("frequency"))) {
        return HomePageSort::Frequency;
    }
    if (str::EqI(gSettings->homePageSortBy, StrL("closed"))) {
        return HomePageSort::Closed;
    }
    return HomePageSort::Opened;
}

void FileHistoryGetHomePageOrder(Vec<FileState*>& list) {
    switch (GetHomePageSort()) {
        case HomePageSort::Frequency:
            GetSortedStates(list, cmpOpenCount);
            break;
        case HomePageSort::Closed:
            GetSortedStates(list, cmpRecentlyClosed);
            break;
        default:
            GetSortedStates(list, cmpRecentlyOpened);
            break;
    }
}

// removes file history entries which shouldn't be saved anymore
// (see the loop below for the details)
void FileHistoryPurge(bool alwaysUseDefaultState) {
    // minOpenCount is set to the number of times a file must have been
    // opened to be kept (provided that there is no other valuable
    // information about the file to be remembered)
    int minOpenCount = 0;
    if (alwaysUseDefaultState) {
        Vec<FileState*> frequencyList;
        FileHistoryGetFrequencyOrder(frequencyList);
        if (len(frequencyList) > kFileHistoryMaxFrequent) {
            auto* el = frequencyList[kFileHistoryMaxFrequent];
            minOpenCount = el->openCount / 2;
        }
    }

    for (int j = len(*gStates); j > 0; j--) {
        FileState* state = (*gStates)[j - 1];
        // never forget pinned documents, documents we've remembered a password for and
        // documents for which there are favorites
        if (state->isPinned || len(state->decryptionKey) > 0 || len(*state->favorites) > 0) {
            continue;
        }
        bool missing = state->isMissing && (alwaysUseDefaultState || state->useDefaultState);
        bool infrequent = alwaysUseDefaultState && state->openCount < minOpenCount && j > kFileHistoryMaxRecent;
        if (!missing && j <= kFileHistoryMaxFiles && !infrequent) {
            continue;
        }
        VecRemoveAt(*gStates, j - 1);
        // SaveSettings() purges on every document load / tab close, so this
        // can run while the home page is up and pointing at `state`
        HomePageInvalidateLayoutCache();
        DeleteFileState(state);
    }
}

// recently closed tabs and windows, most recent at the end
static Vec<ClosedDocuments*> gClosedDocuments;

int RecentlyClosedDocumentsCount() {
    return len(gClosedDocuments);
}

void RememberRecentlyClosedDocument(Str path) {
    if (str::IsEmptyOrWhiteSpace(path)) {
        return;
    }
    auto* closed = new ClosedDocuments();
    closed->paths.Append(path);
    VecAppend(gClosedDocuments, closed);
}

// A window with one document stays a closed tab: closing a window's last tab
// already remembered it before closing the window.
void RememberRecentlyClosedWindow(const StrVec& paths, int activeIdx) {
    int n = len(paths);
    if (n == 0) {
        return;
    }
    if (n == 1) {
        int nClosed = len(gClosedDocuments);
        ClosedDocuments* last = nClosed > 0 ? gClosedDocuments[nClosed - 1] : nullptr;
        bool alreadyLast = last && !last->isWindow && str::Eq(last->paths[0], paths[0]);
        if (!alreadyLast) {
            RememberRecentlyClosedDocument(paths[0]);
        }
        return;
    }
    auto* closed = new ClosedDocuments();
    for (int i = 0; i < n; i++) {
        closed->paths.Append(paths[i]);
    }
    closed->activeIdx = limitValue(activeIdx, 0, n - 1);
    closed->isWindow = true;
    VecAppend(gClosedDocuments, closed);
}

// caller owns the result; null when nothing was closed
ClosedDocuments* PopRecentlyClosed() {
    int n = len(gClosedDocuments);
    if (n == 0) {
        return nullptr;
    }
    return VecPop(gClosedDocuments);
}

// --- thumbnail cache delete

// Delete cached thumbnails for file-history entries marked missing (issue #4286).
// The old "delete any thumb not in the frequent list" logic was disabled after
// a StrVec rewrite: missing files in GetFrequencyOrder and Remove() behavior
// made it too aggressive. Only purge thumbs for states we already know are gone.
void CleanUpThumbnailCache() {
    if (!gStates) {
        return;
    }
    for (FileState* fs : *gStates) {
        // Pinned missing entries still appear on the home page.
        if (!fs || !fs->isMissing || len(fs->filePath) == 0 || fs->isPinned) {
            continue;
        }
        logf("CleanUpThumbnailCache: deleting thumb for missing '%s'\n", fs->filePath);
        DeleteThumbnailForFile(fs->filePath);
        FreePixmap(fs->thumbnail);
        fs->thumbnail = nullptr;
    }
}

// --- file existence check

extern void MaybeRedrawHomePage();

// document path is either a file or a directory
// (when browsing images inside directory).
bool DocumentPathExists(Str path) {
    if (file::Exists(path) || dir::Exists(path)) {
        return true;
    }
    if (len(path) <= 2) {
        return false;
    }
    Str pos = str::SliceFromCharLast(Str(path.s + 2, path.len - 2), ':');
    if (len(pos) == 0) {
        return false;
    }
    // remove information needed for pointing at embedded documents
    // (e.g. "C:\path\file.pdf:3:0") to check at least whether the
    // container document exists
    TempStr realPath = str::DupTemp(Str(path.s, (int)(pos.s - path.s)));
    return file::Exists(realPath);
}

struct CheckFilesExistData {
    StrVec toCheck;
    StrVec missing;
};

static void HideMissingFiles(CheckFilesExistData* d) {
    for (Str path : d->missing) {
        FileHistoryDemote(path, true);
    }
    // update the Frequently Read page in case it's been displayed already
    MaybeRedrawHomePage();
    delete d;
}

static void CheckFilesExistAsync(CheckFilesExistData* d) {
    StrVec& toCheck = d->toCheck;
    // filters all file paths on network drives, removable drives and
    // all paths which still exist from the list (remaining paths will
    // be marked as inexistent in the file history)
    int n = len(toCheck);
    for (int i = 0; i < n; i++) {
        Str path = toCheck[i];
        if (len(path) == 0) {
            continue;
        }
        // files on network / removable drives can be temporarily missing
        if (!path::IsOnFixedDrive(path)) {
            continue;
        }
        if (DocumentPathExists(path)) {
            continue;
        }
        d->missing.Append(path);
        logf("FileExistenceChecker: missing '%s' at %d\n", path, i + 1);
    }

    Func0 fn = MkFunc0<CheckFilesExistData>(HideMissingFiles, d);
    uitask::Post(fn, "HideMissingFiles");
}

static void GetFilePathsToCheck(StrVec& toCheck) {
    FileState* fs;
    for (int i = 0; i < 2 * kFileHistoryMaxRecent && (fs = FileHistoryGet(i)) != nullptr; i++) {
        if (!fs->isMissing) {
            toCheck.Append(fs->filePath);
        }
    }
    // then the most frequently opened documents not listed yet. History
    // paths are unique, so only the recent ones above can repeat
    int nRecent = len(toCheck);
    Vec<FileState*> frequencyList;
    FileHistoryGetFrequencyOrder(frequencyList);
    int iMax = std::min(2 * kFileHistoryMaxFrequent, len(frequencyList));
    for (int i = 0; i < iMax; i++) {
        fs = frequencyList[i];
        bool listed = false;
        for (int j = 0; j < nRecent && !listed; j++) {
            listed = str::Eq(toCheck[j], fs->filePath);
        }
        if (!listed) {
            toCheck.Append(fs->filePath);
        }
    }
}

void RemoveNonExistentFilesAsync() {
    auto* d = new CheckFilesExistData();
    GetFilePathsToCheck(d->toCheck);
    if (len(d->toCheck) == 0) {
        // nothing to check, so no CheckFilesExistAsync to hand ownership to
        delete d;
        return;
    }
    logf("RemoveNonExistentFilesAsync: starting CheckFilesExistAsync to check %d files\n", len(d->toCheck));
    Func0 fn = MkFunc0<CheckFilesExistData>(CheckFilesExistAsync, d);
    RunAsync(fn, StrL("CheckFilesExistAsync"));
}
