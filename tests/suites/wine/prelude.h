/* Tezhip's external test suites, X2 (tests/suites/README.md): the first header of each X2 translation
 * unit. Wine's tests and test framework are Windows code: the C library's headers come first, for
 * macOS, then _WIN32 is defined, so their Windows headers resolve to the compat directory's (over
 * Tezhip's header), as X1's D3D11 backend does (tests/suites/vkd3d/runner_d3d11.c). */
#include <assert.h>
#include <ctype.h>
#include <float.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define _WIN32 1
