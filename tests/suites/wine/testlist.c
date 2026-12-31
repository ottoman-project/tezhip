/* Tezhip's external test suites, X2 and X3 (tests/suites/README.md): Wine's test framework (include/wine/test.h,
 * unmodified, with its main) and the test list, as Wine's build generates for a test module:
 * TEZHIP_WINE_MODULE names the module (d3d11 or dxgi), TEZHIP_WINE_FUNC its START_TEST function. */
#include "prelude.h"
#define STANDALONE
#include "wine/test.h"

#ifndef TEZHIP_WINE_MODULE
#define TEZHIP_WINE_MODULE "d3d11"
#define TEZHIP_WINE_FUNC func_d3d11
#endif
extern void TEZHIP_WINE_FUNC(void);
const struct test winetest_testlist[] = { { TEZHIP_WINE_MODULE, TEZHIP_WINE_FUNC }, { 0, 0 } };
