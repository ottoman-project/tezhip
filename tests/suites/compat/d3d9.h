/* Tezhip's external test suites (tests/suites/README.md): <d3d9.h> for third-party Direct3D 9 tests (X7,
 * X8), over Tezhip's own header and each method's COBJMACROS macro (generated from it by
 * tests/suites/tools/cobjmacros.py). The library is libtezhip_d3d9, which d3d9.dll's LoadLibraryA
 * opens by the path the run gives (compat/win32.c).
 *
 * The compat <windows.h> already holds Tezhip's D3D11 and DXGI declarations, so this gives the rest of
 * what <d3d11_4.h> gives (the SDK's data declarations and d3dcommon's), and marks vkd3d's own DXGI and
 * d3dcommon headers included, as vkd3d's D3D11 runner does: on Windows those types come from the SDK,
 * here from the same compat headers. */
#ifndef TEZHIP_SUITES_D3D9_H
#define TEZHIP_SUITES_D3D9_H
#include "d3d11_4.h"
#define __vkd3d_d3dcommon_h__
#define __vkd3d_dxgibase_h__
#define __vkd3d_dxgiformat_h__
/* The D3D12 address modes vkd3d's D3D9 runner names, which tezhip_suites_d3d.h's stand-in for
 * vkd3d_d3d12.h gives as D3D11's type: the same values. */
#define D3D12_TEXTURE_ADDRESS_MODE_WRAP D3D11_TEXTURE_ADDRESS_WRAP
#define D3D12_TEXTURE_ADDRESS_MODE_MIRROR D3D11_TEXTURE_ADDRESS_MIRROR
#define D3D12_TEXTURE_ADDRESS_MODE_CLAMP D3D11_TEXTURE_ADDRESS_CLAMP
#define D3D12_TEXTURE_ADDRESS_MODE_BORDER D3D11_TEXTURE_ADDRESS_BORDER
#define D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE D3D11_TEXTURE_ADDRESS_MIRROR_ONCE
#include "tezhip/d3d9.h"
#include "tezhip_suites_cobjmacros_d3d9.h"
#endif
