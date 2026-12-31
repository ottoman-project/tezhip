/* Tezhip's D3D12 sample gate: DirectInput's keyboard and mouse as MiniEngine polls them, over the window's keys and cursor
 * (GetAsyncKeyState, GetCursorPos): scan codes for the keys that steer it, and the cursor's movement since the last poll. */
#pragma once
#include "miniengine.h"
struct DIMOUSESTATE2 { LONG lX, lY, lZ; BYTE rgbButtons[8]; };
struct DIPROPHEADER { DWORD dwSize, dwHeaderSize, dwObj, dwHow; };
struct DIPROPDWORD { DIPROPHEADER diph; DWORD dwData; };
enum tezhip_samples_input_kind { GUID_SysKeyboard, GUID_SysMouse };
struct IDirectInputDevice8A {
    tezhip_samples_input_kind kind;
    POINT last = {-1, -1};
    HRESULT SetDataFormat(const void *) { return S_OK; }
    HRESULT SetCooperativeLevel(HWND, DWORD) { return S_OK; }
    HRESULT SetProperty(int, const DIPROPHEADER *) { return S_OK; }
    HRESULT Acquire() { return S_OK; }
    HRESULT Unacquire() { return S_OK; }
    void Release() { delete this; }
    HRESULT GetDeviceState(DWORD size, void *out) {
        std::memset(out, 0, size);
        if (kind == GUID_SysMouse) {
            auto *mouse = static_cast<DIMOUSESTATE2 *>(out);
            POINT now;
            if (GetCursorPos(&now)) {
                if (last.x >= 0) { mouse->lX = now.x - last.x; mouse->lY = now.y - last.y; }
                last = now;
            }
            const int buttons[] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON};
            for (int k = 0; k < 3; k++) mouse->rgbButtons[k] = (GetAsyncKeyState(buttons[k]) & 0x8000) ? 0x80 : 0;
            return S_OK;
        }
        auto *keys = static_cast<unsigned char *>(out);
        const auto put = [&](int scan, int key) { if (GetAsyncKeyState(key) & 0x8000) keys[scan] = 0x80; };
        const char rows[] = "1234567890";
        for (int k = 0; k < 10; k++) put(2 + k, rows[k]);
        const char top[] = "QWERTYUIOP", home[] = "ASDFGHJKL", bottom[] = "ZXCVBNM";
        for (int k = 0; top[k]; k++) put(16 + k, top[k]);
        for (int k = 0; home[k]; k++) put(30 + k, home[k]);
        for (int k = 0; bottom[k]; k++) put(44 + k, bottom[k]);
        const int others[][2] = {{1, 0x1B}, {14, 0x08}, {15, 0x09}, {28, 0x0D}, {29, 0x11}, {42, 0x10}, {57, 0x20},
                                 {200, 0x26}, {203, 0x25}, {205, 0x27}, {208, 0x28}};
        for (const auto &other : others) put(other[0], other[1]);
        return S_OK;
    }
};
struct IDirectInput8A {
    HRESULT CreateDevice(tezhip_samples_input_kind kind, IDirectInputDevice8A **out, void *) { *out = new IDirectInputDevice8A{kind}; return S_OK; }
    void Release() { delete this; }
};
enum { IID_IDirectInput8, DISCL_EXCLUSIVE = 1, DISCL_NONEXCLUSIVE = 2, DISCL_FOREGROUND = 4, DIPH_DEVICE = 0, DIPROP_BUFFERSIZE = 1 };
inline const int c_dfDIKeyboard = 0, c_dfDIMouse2 = 0;
inline HRESULT DirectInput8Create(void *, DWORD, int, void **out, void *) { *out = new IDirectInput8A; return S_OK; }
