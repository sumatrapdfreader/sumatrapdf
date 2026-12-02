/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

TempStr FormatPdfDateLocalTimeTemp(time_t secs);
TempStr FormatPdfDateNowTemp();
bool ParsePdfDateLocalTime(Str s, time_t* out);
