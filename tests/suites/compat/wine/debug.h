/* Tezhip's external test suites: <wine/debug.h>, the debug-string helpers Wine's tests and test
 * framework use (tests/suites/compat/win32.c). */
#ifndef TEZHIP_SUITES_WINE_DEBUG_H
#define TEZHIP_SUITES_WINE_DEBUG_H
#include "windows.h"
const char *wine_dbg_sprintf(const char *format, ...) __attribute__((format(printf, 1, 2)));
const char *wine_dbgstr_an(const char *text, int count);
const char *wine_dbgstr_wn(const WCHAR *text, int count);
const char *wine_dbgstr_guid(const GUID *guid);
const char *wine_dbgstr_point(const POINT *point);
const char *wine_dbgstr_rect(const RECT *rect);
const char *wine_dbgstr_longlong(ULONGLONG value);
static inline const char *wine_dbgstr_a(const char *text) { return wine_dbgstr_an(text, -1); }
static inline const char *wine_dbgstr_w(const WCHAR *text) { return wine_dbgstr_wn(text, -1); }
static inline const char *debugstr_a(const char *text) { return wine_dbgstr_an(text, -1); }
static inline const char *debugstr_an(const char *text, int count) { return wine_dbgstr_an(text, count); }
static inline const char *debugstr_w(const WCHAR *text) { return wine_dbgstr_wn(text, -1); }
static inline const char *debugstr_wn(const WCHAR *text, int count) { return wine_dbgstr_wn(text, count); }
static inline const char *debugstr_guid(const GUID *guid) { return wine_dbgstr_guid(guid); }
#endif
