/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct MainWindow;
struct FileSearchJob;

struct FileSearchHit {
    Str path; // only the heading stores the file path
    Str label;
    int page = 0; // 0 for the file heading
    int start = 0;
    int end = 0;
    int boldStart = 0; // byte range within label
    int boldLen = 0;
};

struct FileSearch {
    Vec<FileSearchHit> rows;
    Str statusKey; // literal, empty for counts
    int matches = 0;
    int files = 0;
    int skipped = 0;
    Func0 updated;
    FileSearchJob* job = nullptr;

    FileSearch();
    ~FileSearch();
    void Start(Str query, Str folder, bool tabs, bool recursive, bool regex, bool matchCase);
    void Stop();
    void Open(MainWindow* win, int index);
    void SetStatus(Str key);
    Str StatusTemp() const;
};

TempStr FileSearchFolderTemp(MainWindow* win);
void ShowFindInFiles(MainWindow* win);
FileSearch* FileSearchForTest(MainWindow** owner);
