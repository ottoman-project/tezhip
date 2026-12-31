/* Tezhip's D3D11 sample gate: included first in DXVK's apps. Their common/str.h defines a strlcpy of
 * its own, which macOS's C library declares too: the library's is declared first, and theirs is
 * renamed. */
#include <string.h>
#define strlcpy tezhip_samples_dxvk_strlcpy
