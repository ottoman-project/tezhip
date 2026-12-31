/* Tezhip's external test suites, X3 (tests/suites/README.md): <d3d12.h>. For X3's D3D12 cases
 * (TEZHIP_SUITES_D3D12) it is Tezhip's, which <windows.h> has included already; otherwise empty, and a
 * test naming D3D12 does not compile (adapt.py drops it, with its reason). */
#ifdef TEZHIP_SUITES_D3D12
#include "tezhip/d3d12.h"
#endif
