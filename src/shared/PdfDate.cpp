/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"

#include "PdfDate.h"

// "YYYY-MM-DD HH:MM[:SS]" in local time, the format FormatPdfDateLocalTimeTemp
// shows; false when the text is not such a date
bool ParsePdfDateLocalTime(Str s, time_t* out) {
    if (len(s) == 0) {
        // CStrTemp() is null then, which sscanf doesn't take
        return false;
    }
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, se = 0;
    int n = sscanf(CStrTemp(s), "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &se);
    if (n < 5) {
        return false;
    }
    if (y < 1970 || y > 9999 || mo < 1 || mo > 12 || d < 1 || d > 31 || h < 0 || h > 23 || mi < 0 || mi > 59 ||
        se < 0 || se > 59) {
        return false;
    }
    struct tm tm{};
    tm.tm_year = y - 1900;
    tm.tm_mon = mo - 1;
    tm.tm_mday = d;
    tm.tm_hour = h;
    tm.tm_min = mi;
    tm.tm_sec = se;
    tm.tm_isdst = -1;
    time_t t = mktime(&tm);
    if (t == (time_t)-1) {
        return false;
    }
    *out = t;
    return true;
}

// mupdf reports a missing or bad date as -1; macOS's localtime would format it
// as 1970, Windows' fails
TempStr FormatPdfDateLocalTimeTemp(time_t secs) {
    if (secs <= 0) {
        return {};
    }
    struct tm tm;
    if (!LocalTime(secs, &tm)) {
        return {};
    }
    char buf[64];
    size_t n = strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", &tm);
    return str::DupTemp(Str(buf, (int)n));
}

// The current time as a PDF date, "D:YYYYMMDDHHmmSSOHH'mm'", where O is the
// relationship of local time to UTC. Stamps CreationDate/ModDate (issue #949).
TempStr FormatPdfDateNowTemp() {
    time_t t = time(nullptr);
    struct tm lt{};
    struct tm gt{};
    LocalTime(t, &lt);
#if OS_WIN
    gmtime_s(&gt, &t);
#else
    gmtime_r(&t, &gt);
#endif
    // local minus UTC, in minutes; the day can differ across midnight
    int off = (lt.tm_hour - gt.tm_hour) * 60 + (lt.tm_min - gt.tm_min);
    int dayDiff = lt.tm_yday - gt.tm_yday;
    if (dayDiff == 1 || dayDiff < -1) {
        off += 24 * 60;
    } else if (dayDiff == -1 || dayDiff > 1) {
        off -= 24 * 60;
    }
    char sign = '+';
    if (off < 0) {
        sign = '-';
        off = -off;
    }
    int offH = off / 60;
    int offM = off % 60;
    return fmt("D:%04d%02d%02d%02d%02d%02d%c%02d'%02d'", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour,
               lt.tm_min, lt.tm_sec, sign, offH, offM);
}
