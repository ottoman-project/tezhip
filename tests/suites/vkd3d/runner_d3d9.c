/* Tezhip's external test suites, X7 (tests/suites/README.md): vkd3d's Direct3D 9 shader runner backend
 * (tests/shader_runner_d3d9.c of the pinned vkd3d snapshot), compiled unmodified against Tezhip's D3D9
 * library, as runner_d3d11.c compiles the D3D11 one: the system headers first, then _WIN32 for this
 * translation unit, whose <d3d9.h> and <windows.h> resolve to the suites' compat directory. */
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
#include "shader_runner_d3d9.c"
