/* Tezhip's external test suites, X3 (tests/suites/README.md): <d3d10_1.h>: its data declarations are the
 * generated SDK header's (Wine's d3d10_1.idl) and its device creation function the IDL's cpp_quote
 * declares. The suites' D3D10CreateDevice1 (wine/dxgi_device.c) makes Tezhip's device as a DXGI
 * device for DXGI's tests ("Policy" in tests/suites/README.md); D3D10's interfaces stay opaque. */
#ifndef TEZHIP_SUITES_D3D10_1_H
#define TEZHIP_SUITES_D3D10_1_H
#include "d3d10.h"
/* X12 to X14 (TEZHIP_SUITES_D3D10) have Tezhip's <tezhip/d3d10.h>, through d3d10.h. */
#ifndef TEZHIP_SUITES_D3D10
#include <d3d10misc.h>
HRESULT WINAPI D3D10CreateDevice1(IDXGIAdapter*,D3D10_DRIVER_TYPE,
    HMODULE,UINT,D3D10_FEATURE_LEVEL1,UINT,ID3D10Device1**);
#endif
#endif
