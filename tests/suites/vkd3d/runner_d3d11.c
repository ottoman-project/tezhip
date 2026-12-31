/* Tezhip's external test suites, X1 (tests/suites/README.md): vkd3d's D3D11 shader runner backend
 * (tests/shader_runner_d3d11.c of the pinned vkd3d snapshot), compiled unmodified against Tezhip's
 * D3D11 library. It is written for Windows alone (#ifdef _WIN32): the system headers it and vkd3d's
 * test headers use come first, then _WIN32 is defined for this translation unit, and its Windows
 * headers resolve to the suites' compat directory (d3d11_4.h over Tezhip's header, windows.h). */
#include <assert.h>
#include <ctype.h>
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
#include "shader_runner_d3d11.c"
