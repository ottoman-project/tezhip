/* Tezhip's D3D11 sample gate (tests/samples/README.md): the little of <windows.h> the sample apps use,
 * in C++ on macOS. The base types are Tezhip's header's. A window is a Tezhip window token over a
 * CAMetalLayer, either offscreen (frames captured) or in an on-screen NSWindow
 * (tests/samples/compat/runtime.cpp and window.mm).
 *
 * Wide strings: the DirectX SDK tutorials build with -fshort-wchar, as on Windows, so wchar_t is
 * WCHAR; DXVK's apps build without it (their std::wstring needs the C library's wchar_t), so
 * WCHAR stays a 16-bit integer there. The wide functions here take wchar_t strings either way and
 * convert them to UTF-8 inline, in the caller's width, for the runtime's narrow ones. */
#ifndef TEZHIP_SAMPLES_WINDOWS_H
#define TEZHIP_SAMPLES_WINDOWS_H
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sal.h>
/* D3D12 samples (TEZHIP_SAMPLES_D3D12): Tezhip's d3d12.h first, as it asks, which includes d3d11.h. */
#ifdef TEZHIP_SAMPLES_D3D12
#include <tezhip/d3d12.h>
#ifndef TEZHIP_SAMPLES_PAINTS
#define TEZHIP_SAMPLES_PAINTS 1
#endif
#endif
#include <tezhip/d3d11.h>

#define WINAPI
#define CALLBACK
#define APIENTRY
#define CONST const
#define VOID void
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#define FAR
#define NEAR
#define UNICODE 1
#define _WIN32_WINNT_WIN8 0x0602
#define _WIN32_WINNT_WIN10 0x0A00
#ifndef _WIN32_WINNT
#define _WIN32_WINNT _WIN32_WINNT_WIN10
#endif

typedef void *LPVOID;
typedef const void *LPCVOID;
typedef void *HINSTANCE;
typedef struct HICON__ *HICON;
typedef HICON HCURSOR;
typedef struct HBRUSH__ *HBRUSH;
typedef struct HMENU__ *HMENU;
typedef char CHAR;
typedef int16_t SHORT;
typedef uint16_t USHORT;
typedef BYTE BOOLEAN;
typedef WCHAR *LPWSTR;
typedef wchar_t TCHAR;
typedef const wchar_t *LPCTSTR;
typedef wchar_t *LPTSTR;
typedef uintptr_t WPARAM;
typedef intptr_t LPARAM;
typedef intptr_t LRESULT;
typedef intptr_t LONG_PTR;
typedef uintptr_t UINT_PTR;
typedef uintptr_t ULONG_PTR;
typedef uintptr_t DWORD_PTR;
typedef uint16_t ATOM;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef int64_t INT64;
typedef uint64_t ULONGLONG;
typedef DWORD *LPDWORD;
typedef LRESULT (*WNDPROC)(HWND, UINT, WPARAM, LPARAM);

#define TEXT(text) L##text
#define _T(text) L##text
#define UNREFERENCED_PARAMETER(parameter) (void)(parameter)
#define ZeroMemory(destination, length) std::memset((destination), 0, (length))
#define ARRAYSIZE(array) (sizeof(array) / sizeof((array)[0]))
#define _countof ARRAYSIZE
#define MAKEINTRESOURCE(id) ((wchar_t *)(uintptr_t)(WORD)(id))
#define MAKEINTRESOURCEW MAKEINTRESOURCE
#define LOWORD(value) ((WORD)((uintptr_t)(value) & 0xffff))
#define HIWORD(value) ((WORD)(((uintptr_t)(value) >> 16) & 0xffff))
#define LOBYTE(value) ((BYTE)((uintptr_t)(value) & 0xff))
#define HIBYTE(value) ((BYTE)(((uintptr_t)(value) >> 8) & 0xff))
#define MAKEWORD(low, high) ((WORD)(((BYTE)(low)) | ((WORD)((BYTE)(high))) << 8))
#define MAKELPARAM(low, high) ((LPARAM)(DWORD)(((WORD)(low)) | ((DWORD)(WORD)(high) << 16)))
#define MAKEWPARAM(low, high) ((WPARAM)(DWORD)(((WORD)(low)) | ((DWORD)(WORD)(high) << 16)))
#define DECLARE_HANDLE(name) typedef struct name##__ *name
#define HRESULT_FROM_WIN32(error) ((HRESULT)(error) <= 0 ? (HRESULT)(error) : (HRESULT)(((error) & 0x0000ffff) | 0x80070000))
#define IID_PPV_ARGS(pointer) __uuidof(**(pointer)), reinterpret_cast<void **>(pointer)
/* winnt.h's bitwise operators for a flag enumeration. */
#define DEFINE_ENUM_FLAG_OPERATORS(type) \
    inline constexpr type operator|(type a, type b) noexcept { return type((int)a | (int)b); } \
    inline type &operator|=(type &a, type b) noexcept { return a = a | b; } \
    inline constexpr type operator&(type a, type b) noexcept { return type((int)a & (int)b); } \
    inline type &operator&=(type &a, type b) noexcept { return a = a & b; } \
    inline constexpr type operator~(type a) noexcept { return type(~(int)a); } \
    inline constexpr type operator^(type a, type b) noexcept { return type((int)a ^ (int)b); } \
    inline type &operator^=(type &a, type b) noexcept { return a = a ^ b; }

/* Windows' system errors the samples name (winerror.h). */
#define ERROR_SUCCESS 0L
#define ERROR_FILE_NOT_FOUND 2L
#define ERROR_INVALID_HANDLE 6L
#define ERROR_NOT_ENOUGH_MEMORY 8L
#define ERROR_INVALID_DATA 13L
#define ERROR_HANDLE_EOF 38L
#define ERROR_NOT_SUPPORTED 50L
#define ERROR_INVALID_PARAMETER 87L
#define ERROR_ARITHMETIC_OVERFLOW 534L

/* Windows and messages. */
typedef struct tagWNDCLASSEXW {
    UINT cbSize;
    UINT style;
    WNDPROC lpfnWndProc;
    int cbClsExtra;
    int cbWndExtra;
    HINSTANCE hInstance;
    HICON hIcon;
    HCURSOR hCursor;
    HBRUSH hbrBackground;
    const wchar_t *lpszMenuName;
    const wchar_t *lpszClassName;
    HICON hIconSm;
} WNDCLASSEXW, WNDCLASSEX;
typedef struct tagMSG { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG;
typedef struct tagPAINTSTRUCT { HDC hdc; BOOL fErase; RECT rcPaint; BOOL fRestore; BOOL fIncUpdate; BYTE rgbReserved[32]; } PAINTSTRUCT;
#define CS_VREDRAW 0x0001
#define CS_HREDRAW 0x0002
#define COLOR_WINDOW 5
#define IDC_ARROW MAKEINTRESOURCE(32512)
#define IDI_APPLICATION MAKEINTRESOURCE(32512)
#define WS_OVERLAPPED 0x00000000L
#define WS_CAPTION 0x00C00000L
#define WS_SYSMENU 0x00080000L
#define WS_THICKFRAME 0x00040000L
#define WS_MINIMIZEBOX 0x00020000L
#define WS_MAXIMIZEBOX 0x00010000L
#define WS_VISIBLE 0x10000000L
#define WS_OVERLAPPEDWINDOW (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)
#define CW_USEDEFAULT ((int)0x80000000)
#define SW_HIDE 0
#define SW_SHOWNORMAL 1
#define SW_SHOW 5
#define SW_SHOWDEFAULT 10
#define PM_NOREMOVE 0x0000
#define PM_REMOVE 0x0001
#define WM_NULL 0x0000
#define WM_CREATE 0x0001
#define WM_DESTROY 0x0002
#define WM_SIZE 0x0005
#define WM_PAINT 0x000F
#define WM_CLOSE 0x0010
#define WM_QUIT 0x0012
#define WM_KEYDOWN 0x0100
#define WM_KEYUP 0x0101
#define MB_OK 0x00000000L
#define MB_ICONERROR 0x00000010L
#define INFINITE 0xFFFFFFFF
/* Virtual keys the samples' cameras and toggles read (letters and digits are their characters). */
#define VK_BACK 0x08
#define VK_TAB 0x09
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_ESCAPE 0x1B
#define VK_SPACE 0x20
#define VK_PRIOR 0x21
#define VK_NEXT 0x22
#define VK_END 0x23
#define VK_HOME 0x24
#define VK_LEFT 0x25
#define VK_UP 0x26
#define VK_RIGHT 0x27
#define VK_DOWN 0x28
#define VK_ADD 0x6B
#define VK_SUBTRACT 0x6D
#define VK_F1 0x70
#define VK_OEM_PLUS 0xBB
#define VK_OEM_MINUS 0xBD
#define WAIT_OBJECT_0 0x00000000L
#define WAIT_TIMEOUT 0x00000102L
#define WAIT_FAILED 0xFFFFFFFF

/* The runtime's narrow side (tests/samples/compat/runtime.cpp). */
extern "C" {
ATOM tezhip_samples_register_class(WNDPROC procedure, const char *name);
HWND tezhip_samples_create_window(const char *class_name, const char *title, int width, int height, LPVOID parameter, int paints);
LONG_PTR tezhip_samples_window_long(HWND window, int index, LONG_PTR value, BOOL set);
HANDLE tezhip_samples_create_event(BOOL manual, BOOL initial);
BOOL tezhip_samples_set_event(HANDLE event, BOOL set);
HANDLE tezhip_samples_create_thread(DWORD (*routine)(LPVOID), LPVOID parameter, BOOL suspended);
DWORD tezhip_samples_resume_thread(HANDLE thread);
DWORD tezhip_samples_wait_many(DWORD count, const HANDLE *handles, BOOL all, DWORD milliseconds);
BOOL tezhip_samples_set_title(HWND window, const char *title);
BOOL tezhip_samples_peek(MSG *message, UINT remove);
LRESULT tezhip_samples_dispatch(const MSG *message);
void tezhip_samples_quit(int code);
BOOL tezhip_samples_client_rect(HWND window, RECT *rect);
int tezhip_samples_message_box(const char *text, const char *caption);
void tezhip_samples_debug_string(const char *text);
ULONGLONG tezhip_samples_ticks(void);
BOOL tezhip_samples_counter(LARGE_INTEGER *counter);
BOOL tezhip_samples_frequency(LARGE_INTEGER *frequency);
DWORD tezhip_samples_wait(HANDLE handle, DWORD milliseconds);
DWORD tezhip_samples_last_error(void);
HANDLE tezhip_samples_open(const char *path);  /* null when it cannot */
BOOL tezhip_samples_size(HANDLE file, LARGE_INTEGER *size);
BOOL tezhip_samples_read(HANDLE file, void *buffer, DWORD size, DWORD *read);
BOOL tezhip_samples_close(HANDLE handle);
}

/* A wide string in UTF-8, from wchar_t of either width: UTF-16 with -fshort-wchar, else UTF-32. */
inline std::string tezhip_samples_utf8(const wchar_t *text) {
    std::string out;
    if (!text || (uintptr_t)text <= 0xffff) return out;  /* null, or MAKEINTRESOURCE */
    for (size_t k = 0; text[k]; k++) {
        uint32_t c = (uint32_t)text[k];
        if (sizeof(wchar_t) == 2 && c >= 0xd800 && c < 0xdc00 && text[k + 1]) {
            c = 0x10000 + ((c - 0xd800) << 10) + ((uint32_t)text[k + 1] - 0xdc00);
            k++;
        }
        if (c < 0x80) out += (char)c;
        else if (c < 0x800) { out += (char)(0xc0 | (c >> 6)); out += (char)(0x80 | (c & 0x3f)); }
        else if (c < 0x10000) { out += (char)(0xe0 | (c >> 12)); out += (char)(0x80 | ((c >> 6) & 0x3f)); out += (char)(0x80 | (c & 0x3f)); }
        else { out += (char)(0xf0 | (c >> 18)); out += (char)(0x80 | ((c >> 12) & 0x3f)); out += (char)(0x80 | ((c >> 6) & 0x3f)); out += (char)(0x80 | (c & 0x3f)); }
    }
    return out;
}

inline HICON LoadIconW(HINSTANCE, const wchar_t *) { return nullptr; }
inline HCURSOR LoadCursorW(HINSTANCE, const wchar_t *) { return nullptr; }
#define LoadIcon LoadIconW
#define LoadCursor LoadCursorW
inline ATOM RegisterClassExW(const WNDCLASSEXW *description) {
    return description ? tezhip_samples_register_class(description->lpfnWndProc, tezhip_samples_utf8(description->lpszClassName).c_str()) : 0;
}
#define RegisterClassEx RegisterClassExW
inline BOOL AdjustWindowRect(RECT *, DWORD, BOOL) { return TRUE; }  /* no frame: the client area is the window */
/* A window gets WM_CREATE with a CREATESTRUCT holding the creation parameter. D3D12 samples
 * (TEZHIP_SAMPLES_PAINTS) draw in WM_PAINT, which Windows sends while the window is not validated:
 * their windows get WM_PAINT whenever no other message is waiting, a frame each. 2: for one that draws between
 * messages instead (MiniEngine), which gets none. */
#ifndef TEZHIP_SAMPLES_PAINTS
#define TEZHIP_SAMPLES_PAINTS 0
#endif
typedef struct tagCREATESTRUCTW {
    LPVOID lpCreateParams;
    HINSTANCE hInstance;
    HMENU hMenu;
    HWND hwndParent;
    int cy, cx, y, x;
    LONG style;
    const wchar_t *lpszName;
    const wchar_t *lpszClass;
    DWORD dwExStyle;
} CREATESTRUCTW, CREATESTRUCT, *LPCREATESTRUCTW, *LPCREATESTRUCT;
#define GWLP_WNDPROC (-4)
#define GWLP_HINSTANCE (-6)
#define GWLP_USERDATA (-21)
inline LONG_PTR SetWindowLongPtrW(HWND window, int index, LONG_PTR value) { return tezhip_samples_window_long(window, index, value, TRUE); }
inline LONG_PTR GetWindowLongPtrW(HWND window, int index) { return tezhip_samples_window_long(window, index, 0, FALSE); }
#define SetWindowLongPtr SetWindowLongPtrW
#define GetWindowLongPtr GetWindowLongPtrW
inline HWND CreateWindowExW(DWORD, const wchar_t *class_name, const wchar_t *title, DWORD, int, int, int width, int height, HWND, HMENU,
    HINSTANCE, LPVOID parameter) {
    return tezhip_samples_create_window(tezhip_samples_utf8(class_name).c_str(), tezhip_samples_utf8(title).c_str(), width, height, parameter,
        TEZHIP_SAMPLES_PAINTS);
}
#define CreateWindowW(class_name, title, style, x, y, width, height, parent, menu, instance, parameter) \
    CreateWindowExW(0, class_name, title, style, x, y, width, height, parent, menu, instance, parameter)
#define CreateWindow CreateWindowW
#define CreateWindowEx CreateWindowExW
inline BOOL ShowWindow(HWND, int) { return TRUE; }
inline BOOL UpdateWindow(HWND) { return TRUE; }
inline BOOL SetWindowTextW(HWND window, const wchar_t *title) { return tezhip_samples_set_title(window, tezhip_samples_utf8(title).c_str()); }
#define SetWindowText SetWindowTextW
inline BOOL PeekMessageW(MSG *message, HWND, UINT, UINT, UINT remove) { return tezhip_samples_peek(message, remove); }
#define PeekMessage PeekMessageW
inline BOOL TranslateMessage(const MSG *) { return FALSE; }
inline LRESULT DispatchMessageW(const MSG *message) { return tezhip_samples_dispatch(message); }
#define DispatchMessage DispatchMessageW
inline LRESULT DefWindowProcW(HWND, UINT, WPARAM, LPARAM) { return 0; }
#define DefWindowProc DefWindowProcW
inline void PostQuitMessage(int code) { tezhip_samples_quit(code); }
inline HDC BeginPaint(HWND, PAINTSTRUCT *paint) { if (paint) std::memset(paint, 0, sizeof(*paint)); return nullptr; }
inline BOOL EndPaint(HWND, const PAINTSTRUCT *) { return TRUE; }
inline BOOL GetClientRect(HWND window, RECT *rect) { return tezhip_samples_client_rect(window, rect); }
inline int MessageBoxW(HWND, const wchar_t *text, const wchar_t *caption, UINT) {
    return tezhip_samples_message_box(tezhip_samples_utf8(text).c_str(), tezhip_samples_utf8(caption).c_str());
}
#define MessageBox MessageBoxW
inline void OutputDebugStringA(const char *text) { tezhip_samples_debug_string(text); }
inline void OutputDebugStringW(const wchar_t *text) { tezhip_samples_debug_string(tezhip_samples_utf8(text).c_str()); }
#define OutputDebugString OutputDebugStringW

/* Input, cursors, monitors, DPI and modules, as Dear ImGui's Win32 backend uses them. Screen
 * coordinates are the window's client coordinates (one window, at the screen's origin). Capture runs
 * have no input and no foreground window; on-screen runs deliver the mouse and keys as messages
 * (runtime.cpp's tezhip_samples_peek) and answer the cursor and key state from the window. */
DECLARE_HANDLE(HRGN);
DECLARE_HANDLE(HKL);
typedef void *HGDIOBJ;
typedef DWORD LCID;
#define CS_OWNDC 0x0020
#define CS_CLASSDC 0x0040
#define WM_SETFOCUS 0x0007
#define WM_KILLFOCUS 0x0008
#define WM_SETCURSOR 0x0020
#define WM_INPUTLANGCHANGE 0x0051
#define WM_NCMOUSEMOVE 0x00A0
#define WM_CHAR 0x0102
#define WM_SYSKEYDOWN 0x0104
#define WM_SYSKEYUP 0x0105
#define WM_IME_COMPOSITION 0x010F
#define WM_SYSCOMMAND 0x0112
#define WM_MOUSEMOVE 0x0200
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP 0x0202
#define WM_LBUTTONDBLCLK 0x0203
#define WM_RBUTTONDOWN 0x0204
#define WM_RBUTTONUP 0x0205
#define WM_RBUTTONDBLCLK 0x0206
#define WM_MBUTTONDOWN 0x0207
#define WM_MBUTTONUP 0x0208
#define WM_MBUTTONDBLCLK 0x0209
#define WM_MOUSEWHEEL 0x020A
#define WM_XBUTTONDOWN 0x020B
#define WM_XBUTTONUP 0x020C
#define WM_XBUTTONDBLCLK 0x020D
#define WM_MOUSEHWHEEL 0x020E
#define WM_DEVICECHANGE 0x0219
#define WM_IME_CHAR 0x0286
#define WM_NCMOUSELEAVE 0x02A2
#define WM_MOUSELEAVE 0x02A3
#define SIZE_RESTORED 0
#define SIZE_MINIMIZED 1
#define SC_KEYMENU 0xF100
#define HTCLIENT 1
#define MK_LBUTTON 0x0001
#define MK_RBUTTON 0x0002
#define MK_SHIFT 0x0004
#define MK_CONTROL 0x0008
#define MK_MBUTTON 0x0010
#define WHEEL_DELTA 120
#define GET_WHEEL_DELTA_WPARAM(wparam) ((short)HIWORD(wparam))
#define GET_XBUTTON_WPARAM(wparam) (HIWORD(wparam))
#define XBUTTON1 0x0001
#define XBUTTON2 0x0002
#define KF_EXTENDED 0x0100
#define VK_LBUTTON 0x01
#define VK_RBUTTON 0x02
#define VK_MBUTTON 0x04
#define VK_MENU 0x12
#define VK_PAUSE 0x13
#define VK_CAPITAL 0x14
#define VK_SNAPSHOT 0x2C
#define VK_INSERT 0x2D
#define VK_DELETE 0x2E
#define VK_LWIN 0x5B
#define VK_RWIN 0x5C
#define VK_APPS 0x5D
#define VK_NUMPAD0 0x60
#define VK_NUMPAD1 0x61
#define VK_NUMPAD2 0x62
#define VK_NUMPAD3 0x63
#define VK_NUMPAD4 0x64
#define VK_NUMPAD5 0x65
#define VK_NUMPAD6 0x66
#define VK_NUMPAD7 0x67
#define VK_NUMPAD8 0x68
#define VK_NUMPAD9 0x69
#define VK_MULTIPLY 0x6A
#define VK_DECIMAL 0x6E
#define VK_DIVIDE 0x6F
#define VK_F2 0x71
#define VK_F3 0x72
#define VK_F4 0x73
#define VK_F5 0x74
#define VK_F6 0x75
#define VK_F7 0x76
#define VK_F8 0x77
#define VK_F9 0x78
#define VK_F10 0x79
#define VK_F11 0x7A
#define VK_F12 0x7B
#define VK_F13 0x7C
#define VK_F14 0x7D
#define VK_F15 0x7E
#define VK_F16 0x7F
#define VK_F17 0x80
#define VK_F18 0x81
#define VK_F19 0x82
#define VK_F20 0x83
#define VK_F21 0x84
#define VK_F22 0x85
#define VK_F23 0x86
#define VK_F24 0x87
#define VK_NUMLOCK 0x90
#define VK_SCROLL 0x91
#define VK_LSHIFT 0xA0
#define VK_RSHIFT 0xA1
#define VK_LCONTROL 0xA2
#define VK_RCONTROL 0xA3
#define VK_LMENU 0xA4
#define VK_RMENU 0xA5
#define VK_BROWSER_BACK 0xA6
#define VK_BROWSER_FORWARD 0xA7
#define VK_OEM_COMMA 0xBC
#define VK_OEM_PERIOD 0xBE
#define IDC_IBEAM MAKEINTRESOURCE(32513)
#define IDC_WAIT MAKEINTRESOURCE(32514)
#define IDC_SIZENWSE MAKEINTRESOURCE(32642)
#define IDC_SIZENESW MAKEINTRESOURCE(32643)
#define IDC_SIZEWE MAKEINTRESOURCE(32644)
#define IDC_SIZENS MAKEINTRESOURCE(32645)
#define IDC_SIZEALL MAKEINTRESOURCE(32646)
#define IDC_NO MAKEINTRESOURCE(32648)
#define IDC_HAND MAKEINTRESOURCE(32649)
#define IDC_APPSTARTING MAKEINTRESOURCE(32650)
#define TME_HOVER 0x00000001
#define TME_LEAVE 0x00000002
#define TME_NONCLIENT 0x00000010
#define TME_CANCEL 0x80000000
typedef struct tagTRACKMOUSEEVENT { DWORD cbSize; DWORD dwFlags; HWND hwndTrack; DWORD dwHoverTime; } TRACKMOUSEEVENT, *LPTRACKMOUSEEVENT;
#define MONITOR_DEFAULTTONULL 0x00000000
#define MONITOR_DEFAULTTOPRIMARY 0x00000001
#define MONITOR_DEFAULTTONEAREST 0x00000002
#define LOGPIXELSX 88
#define LOGPIXELSY 90
#define MB_PRECOMPOSED 0x00000001
#define LOCALE_RETURN_NUMBER 0x20000000
#define LOCALE_IDEFAULTANSICODEPAGE 0x00001004
#define SORT_DEFAULT 0x0
#define MAKELCID(language, sort) ((DWORD)((((DWORD)((WORD)(sort))) << 16) | ((DWORD)((WORD)(language)))))
#define GCS_RESULTSTR 0x0800
#define VER_MINORVERSION 0x0000001
#define VER_MAJORVERSION 0x0000002
#define VER_GREATER_EQUAL 3
typedef struct _OSVERSIONINFOEXW {
    DWORD dwOSVersionInfoSize, dwMajorVersion, dwMinorVersion, dwBuildNumber, dwPlatformId;
    WCHAR szCSDVersion[128];
    WORD wServicePackMajor, wServicePackMinor, wSuiteMask;
    BYTE wProductType, wReserved;
} OSVERSIONINFOEXW, RTL_OSVERSIONINFOEXW;
/* winnt.h's condition mask: three bits a type, from the type's bit's index. */
inline ULONGLONG VerSetConditionMask(ULONGLONG mask, DWORD type, BYTE condition) {
    for (int k = 0; k < 8; k++) if (type & (1u << k)) mask |= (ULONGLONG)(condition & 7) << (k * 3);
    return mask;
}
#define VER_SET_CONDITION(mask, type, condition) ((mask) = VerSetConditionMask((mask), (type), (condition)))

extern "C" {
HWND tezhip_samples_foreground(void);
BOOL tezhip_samples_cursor(POINT *point);  /* in the foreground window's client coordinates */
SHORT tezhip_samples_key_state(int key);
void tezhip_samples_sleep(DWORD milliseconds);
}
/* The program's module is its handle (GetModuleHandle(NULL)); no system DLL is loaded or found, so
 * programs take their fallbacks (ImGui's DPI: GetDeviceCaps' 96). */
inline HMODULE GetModuleHandleW(const wchar_t *name) { static char self; return name ? nullptr : (HMODULE)&self; }
inline HMODULE GetModuleHandleA(const char *name) { return GetModuleHandleW(name ? L"" : nullptr); }
#define GetModuleHandle GetModuleHandleW
inline HMODULE LoadLibraryA(const char *) { return nullptr; }
inline HMODULE LoadLibraryW(const wchar_t *) { return nullptr; }
inline void *GetProcAddress(HMODULE, const char *) { return nullptr; }
inline BOOL FreeLibrary(HMODULE) { return TRUE; }
inline BOOL UnregisterClassW(const wchar_t *, HINSTANCE) { return TRUE; }
#define UnregisterClass UnregisterClassW
inline BOOL DestroyWindow(HWND) { return TRUE; }
/* On screen it sleeps; in capture runs, whose time counts frames, it returns at once. */
inline void Sleep(DWORD milliseconds) { tezhip_samples_sleep(milliseconds); }
inline BOOL SetProcessDPIAware(void) { return TRUE; }
/* The one monitor: the output the runtime describes (its Monitor is 1). */
inline HMONITOR MonitorFromPoint(POINT, DWORD) { return (HMONITOR)(uintptr_t)1; }
inline HMONITOR MonitorFromWindow(HWND, DWORD) { return (HMONITOR)(uintptr_t)1; }
inline HDC GetDC(HWND) { return (HDC)(uintptr_t)1; }
inline int ReleaseDC(HWND, HDC) { return 1; }
inline int GetDeviceCaps(HDC, int index) { return index == LOGPIXELSX || index == LOGPIXELSY ? 96 : 0; }
inline HRGN CreateRectRgn(int, int, int, int) { return (HRGN)(uintptr_t)1; }
inline BOOL DeleteObject(HGDIOBJ) { return TRUE; }
inline HWND GetForegroundWindow(void) { return tezhip_samples_foreground(); }
inline BOOL GetCursorPos(POINT *point) { return point ? tezhip_samples_cursor(point) : FALSE; }
inline BOOL SetCursorPos(int, int) { return TRUE; }
inline BOOL ScreenToClient(HWND, POINT *point) { return point != nullptr; }
inline BOOL ClientToScreen(HWND, POINT *point) { return point != nullptr; }
inline HCURSOR SetCursor(HCURSOR) { return nullptr; }
inline HWND tezhip_samples_capture_window(HWND window, BOOL set) { static HWND captured; HWND previous = captured; if (set) captured = window; return previous; }
inline HWND SetCapture(HWND window) { return tezhip_samples_capture_window(window, TRUE); }
inline BOOL ReleaseCapture(void) { tezhip_samples_capture_window(nullptr, TRUE); return TRUE; }
inline HWND GetCapture(void) { return tezhip_samples_capture_window(nullptr, FALSE); }
inline BOOL TrackMouseEvent(LPTRACKMOUSEEVENT) { return TRUE; }
inline SHORT GetKeyState(int key) { return tezhip_samples_key_state(key); }
inline SHORT GetAsyncKeyState(int key) { return tezhip_samples_key_state(key); }
inline LPARAM GetMessageExtraInfo(void) { return 0; }
inline BOOL IsWindowUnicode(HWND) { return TRUE; }
inline BOOL IsDBCSLeadByte(BYTE) { return FALSE; }
inline HKL GetKeyboardLayout(DWORD) { return (HKL)(uintptr_t)0x04090409; }
inline int GetLocaleInfoA(LCID, DWORD, LPSTR, int) { return 0; }
/* Single-byte text widened as Latin-1 (the windows here are Unicode, so ImGui widens nothing). */
inline int MultiByteToWideChar(UINT, DWORD, const char *text, int length, wchar_t *out, int size) {
    int count = length < 0 ? (int)std::strlen(text) + 1 : length;
    if (!size) return count;
    if (size < count) return 0;
    for (int k = 0; k < count; k++) out[k] = (wchar_t)(unsigned char)text[k];
    return count;
}

/* Time: in capture runs, a clock of the frames rendered, so captured frames do not depend on speed. */
inline ULONGLONG GetTickCount64(void) { return tezhip_samples_ticks(); }
inline DWORD GetTickCount(void) { return (DWORD)tezhip_samples_ticks(); }
inline BOOL QueryPerformanceCounter(LARGE_INTEGER *counter) { return tezhip_samples_counter(counter); }
inline BOOL QueryPerformanceFrequency(LARGE_INTEGER *frequency) { return tezhip_samples_frequency(frequency); }
inline DWORD WaitForSingleObject(HANDLE handle, DWORD milliseconds) { return tezhip_samples_wait(handle, milliseconds); }
inline DWORD WaitForSingleObjectEx(HANDLE handle, DWORD milliseconds, BOOL) { return tezhip_samples_wait(handle, milliseconds); }
inline DWORD GetLastError(void) { return tezhip_samples_last_error(); }

/* Files, read-only, as DDSTextureLoader reads them. */
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define GENERIC_READ 0x80000000L
#define FILE_SHARE_READ 0x00000001
#define OPEN_EXISTING 3
#define FILE_ATTRIBUTE_NORMAL 0x00000080
typedef struct _SECURITY_ATTRIBUTES SECURITY_ATTRIBUTES, *LPSECURITY_ATTRIBUTES;
typedef struct _CREATEFILE2_EXTENDED_PARAMETERS {
    DWORD dwSize;
    DWORD dwFileAttributes;
    DWORD dwFileFlags;
    DWORD dwSecurityQosFlags;
    LPSECURITY_ATTRIBUTES lpSecurityAttributes;
    HANDLE hTemplateFile;
} CREATEFILE2_EXTENDED_PARAMETERS;
#define FILE_ATTRIBUTE_NORMAL 0x00000080
#define FILE_FLAG_SEQUENTIAL_SCAN 0x08000000
#define SECURITY_ANONYMOUS 0
#define SECURITY_SQOS_PRESENT 0x00100000
typedef struct _OVERLAPPED OVERLAPPED, *LPOVERLAPPED;
typedef struct _FILE_STANDARD_INFO {
    LARGE_INTEGER AllocationSize;
    LARGE_INTEGER EndOfFile;
    DWORD NumberOfLinks;
    BOOLEAN DeletePending;
    BOOLEAN Directory;
} FILE_STANDARD_INFO;
typedef enum _FILE_INFO_BY_HANDLE_CLASS { FileBasicInfo = 0, FileStandardInfo = 1 } FILE_INFO_BY_HANDLE_CLASS;
/* A file's path in UTF-8, Windows' separators as macOS's. */
inline std::string tezhip_samples_path(const wchar_t *path) {
    std::string out = tezhip_samples_utf8(path);
    for (char &c : out) if (c == '\\') c = '/';
    return out;
}
inline HANDLE CreateFile2(const wchar_t *path, DWORD, DWORD, DWORD, CREATEFILE2_EXTENDED_PARAMETERS *) {
    HANDLE file = tezhip_samples_open(tezhip_samples_path(path).c_str());
    return file ? file : INVALID_HANDLE_VALUE;
}
inline HANDLE CreateFileW(const wchar_t *path, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE) {
    HANDLE file = tezhip_samples_open(tezhip_samples_path(path).c_str());
    return file ? file : INVALID_HANDLE_VALUE;
}
inline BOOL GetFileInformationByHandleEx(HANDLE file, FILE_INFO_BY_HANDLE_CLASS kind, LPVOID out, DWORD size) {
    if (kind != FileStandardInfo || size < sizeof(FILE_STANDARD_INFO)) return FALSE;
    FILE_STANDARD_INFO *info = (FILE_STANDARD_INFO *)out;
    std::memset(info, 0, sizeof(*info));
    if (!tezhip_samples_size(file, &info->EndOfFile)) return FALSE;
    info->AllocationSize = info->EndOfFile;
    info->NumberOfLinks = 1;
    return TRUE;
}
inline BOOL ReadFile(HANDLE file, LPVOID buffer, DWORD size, LPDWORD read, LPOVERLAPPED) {
    DWORD done = 0;
    BOOL result = tezhip_samples_read(file, buffer, size, &done);
    if (read) *read = done;
    return result;
}
inline BOOL CloseHandle(HANDLE handle) { return tezhip_samples_close(handle); }

/* Events and threads, the runtime's own handles: waits, closes and Tezhip's fence and frame events
 * reach them (CloseHandle and WaitForSingleObject tell them from Tezhip's handles and files). */
#define CREATE_EVENT_MANUAL_RESET 0x00000001
#define CREATE_EVENT_INITIAL_SET 0x00000002
#define EVENT_ALL_ACCESS 0x001F0003
#define CREATE_SUSPENDED 0x00000004
#define WAIT_TIMEOUT 0x00000102L
#define WAIT_FAILED 0xFFFFFFFF
typedef DWORD (*LPTHREAD_START_ROUTINE)(LPVOID);
inline HANDLE CreateEventW(LPSECURITY_ATTRIBUTES, BOOL manual, BOOL initial, const wchar_t *) { return tezhip_samples_create_event(manual, initial); }
inline HANDLE CreateEventA(LPSECURITY_ATTRIBUTES, BOOL manual, BOOL initial, const char *) { return tezhip_samples_create_event(manual, initial); }
inline HANDLE CreateEventExW(LPSECURITY_ATTRIBUTES, const wchar_t *, DWORD flags, DWORD) {
    return tezhip_samples_create_event((flags & CREATE_EVENT_MANUAL_RESET) != 0, (flags & CREATE_EVENT_INITIAL_SET) != 0);
}
#define CreateEvent CreateEventW
#define CreateEventEx CreateEventExW
inline BOOL SetEvent(HANDLE event) { return tezhip_samples_set_event(event, TRUE); }
inline BOOL ResetEvent(HANDLE event) { return tezhip_samples_set_event(event, FALSE); }
inline HANDLE CreateThread(LPSECURITY_ATTRIBUTES, SIZE_T, LPTHREAD_START_ROUTINE routine, LPVOID parameter, DWORD flags, LPDWORD id) {
    if (id) *id = 0;
    return tezhip_samples_create_thread(routine, parameter, (flags & CREATE_SUSPENDED) != 0);
}
inline DWORD ResumeThread(HANDLE thread) { return tezhip_samples_resume_thread(thread); }
inline DWORD WaitForMultipleObjects(DWORD count, const HANDLE *handles, BOOL all, DWORD milliseconds) {
    return tezhip_samples_wait_many(count, handles, all, milliseconds);
}
inline DWORD WaitForMultipleObjectsEx(DWORD count, const HANDLE *handles, BOOL all, DWORD milliseconds, BOOL) {
    return tezhip_samples_wait_many(count, handles, all, milliseconds);
}
/* winnt.h's interlocked operations, for 32- and 64-bit integers. */
template <typename T> inline T InterlockedIncrement(volatile T *value) { return __atomic_add_fetch(value, 1, __ATOMIC_SEQ_CST); }
template <typename T> inline T InterlockedDecrement(volatile T *value) { return __atomic_sub_fetch(value, 1, __ATOMIC_SEQ_CST); }
template <typename T, typename U> inline T InterlockedExchange(volatile T *target, U value) {
    return __atomic_exchange_n(target, (T)value, __ATOMIC_SEQ_CST);
}
template <typename T, typename U, typename V> inline T InterlockedCompareExchange(volatile T *target, U exchange, V comparand) {
    T expected = (T)comparand;
    __atomic_compare_exchange_n(target, &expected, (T)exchange, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return expected;
}

/* Narrowing as WideCharToMultiByte does into UTF-8 (CP_UTF8); other code pages are UTF-8 too. */
#define CP_ACP 0
#define CP_UTF8 65001
inline int WideCharToMultiByte(UINT, DWORD, const wchar_t *text, int length, char *out, int size, const char *, BOOL *) {
    /* No std::wstring: with -fshort-wchar the C library's wide functions it calls take another width. */
    size_t count = 0;
    if (length < 0) { while (text[count]) count++; } else { count = (size_t)length; }
    wchar_t *copy = new wchar_t[count + 1];
    for (size_t k = 0; k < count; k++) copy[k] = text[k];
    copy[count] = 0;
    std::string narrow = tezhip_samples_utf8(copy);
    delete[] copy;
    int needed = (int)narrow.size() + (length < 0 ? 1 : 0);
    if (!size) return needed;
    if (size < needed) return 0;
    std::memcpy(out, narrow.c_str(), (size_t)needed);
    return needed;
}
/* D3D12 samples: the rest of what they use, and wide strings of the C library's width from here on
 * (tests/samples/compat/tezhip_samples_d3d12.h). */
#ifdef TEZHIP_SAMPLES_D3D12
#include "tezhip_samples_d3d12.h"
#endif
#endif
