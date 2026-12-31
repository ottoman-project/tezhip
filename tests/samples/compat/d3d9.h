// Tezhip's sample gate: <d3d9.h> for Direct3D 9 samples. Tezhip's header, with Direct3DCreate9 and
// Direct3DCreate9Ex the gate's (runtime_d3d9.cpp): their objects note the device CreateDevice(Ex)
// makes, which a capture waits for (runtime.cpp's wait_device).
#pragma once
#include <windows.h>
#include "tezhip/d3d9.h"

extern "C" IDirect3D9 *tezhip_samples_Direct3DCreate9(UINT sdk);
extern "C" HRESULT tezhip_samples_Direct3DCreate9Ex(UINT sdk, IDirect3D9Ex **output);
#define Direct3DCreate9 tezhip_samples_Direct3DCreate9
#define Direct3DCreate9Ex tezhip_samples_Direct3DCreate9Ex
