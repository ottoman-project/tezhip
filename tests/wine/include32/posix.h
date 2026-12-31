/* Tezhip's C tests as 32-bit Windows programs: what they use of POSIX that llvm-mingw's C library does not have. Included
 * before each source. */
#pragma once
#include <stdlib.h>
#include <time.h>
#define CLOCK_MONOTONIC_RAW CLOCK_MONOTONIC
static inline int setenv(const char *name, const char *value, int over) { return !over && getenv(name) ? 0 : _putenv_s(name, value); }
static inline int unsetenv(const char *name) { return _putenv_s(name, ""); }
