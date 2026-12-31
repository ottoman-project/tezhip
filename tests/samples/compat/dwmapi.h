// Tezhip's sample gate: <dwmapi.h>. No compositor: DwmIsCompositionEnabled answers FALSE, and the
// rest succeed doing nothing.
#pragma once
#include <windows.h>
typedef struct _DWM_BLURBEHIND { DWORD dwFlags; BOOL fEnable; HRGN hRgnBlur; BOOL fTransitionOnMaximized; } DWM_BLURBEHIND;
#define DWM_BB_ENABLE 0x00000001
#define DWM_BB_BLURREGION 0x00000002
inline HRESULT DwmIsCompositionEnabled(BOOL *enabled) { if (enabled) *enabled = FALSE; return S_OK; }
inline HRESULT DwmGetColorizationColor(DWORD *color, BOOL *opaque) { if (color) *color = 0; if (opaque) *opaque = TRUE; return S_OK; }
inline HRESULT DwmEnableBlurBehindWindow(HWND, const DWM_BLURBEHIND *) { return S_OK; }
