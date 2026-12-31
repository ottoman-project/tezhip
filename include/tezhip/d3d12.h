#ifndef TEZHIP_D3D12_H
#define TEZHIP_D3D12_H
/* D3D12's declarations are Microsoft's DirectX-Headers (directx/d3d12.h), over Tezhip's Win32 base
 * types (tezhip/win32.h) through Tezhip's stand-ins for the SDK headers they include: put
 * <prefix>/include/tezhip/stubs on the include path, in place of DirectX-Headers' WSL stubs. As
 * in Tezhip's DXGI, an HWND is a pointer and WCHAR UTF-16 (so SetName takes UTF-16 names).
 * DXGI's declarations are Tezhip's (<tezhip/d3d11.h>, included here after Microsoft's common
 * headers, whose types both share): include this header before <tezhip/d3d11.h>. */
#if defined(TEZHIP_D3D11_H) && !defined(TEZHIP_D3DCOMMON_GIVEN)
#error "include <tezhip/d3d12.h> before <tezhip/d3d11.h>: it declares D3D12's common types"
#endif
#include "win32.h"
/* On macOS and Linux Tezhip implements DirectX-Headers' convention off Windows: methods returning
 * structures return them by value. A Windows program built there that defines _WIN32 itself still
 * gets it. Built for Windows, they return them through a pointer, as Windows' do. */
#if defined(_WIN32) && (defined(__APPLE__) || defined(__linux__))
#define TEZHIP_D3D12_WIN32 _WIN32
#undef _WIN32
#endif
#include <directx/d3d12.h>
#ifdef TEZHIP_D3D12_WIN32
#define _WIN32 TEZHIP_D3D12_WIN32
#endif
#include "d3d11.h"
#define TEZHIP_D3D12_FEATURE_LEVEL ((D3D_FEATURE_LEVEL)0x4b32)
#ifdef __cplusplus
extern "C" {
#endif
/* The function Tezhip signals fence events with (ID3D12Fence::SetEventOnCompletion), the
 * program's Win32 layer's SetEvent: events are the program's objects. Process-wide; until one is
 * set, SetEventOnCompletion takes only NULL events, which block until the fence completes. In
 * Tezhip's d3d12.dll events are Windows' own, and need none. */
void tezhip_d3d12_set_event_signal(HRESULT (*signal)(HANDLE event));
#ifdef __cplusplus
}
#endif
#endif
