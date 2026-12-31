/* Tezhip's external test suites (tests/suites/README.md): the little of <windows.h> third-party D3D11 tests
 * use, on macOS. The base types are Tezhip's header's; the functions are the suites' own
 * (tests/suites/compat/win32.c): a window is a Tezhip window token over an offscreen CAMetalLayer
 * (tezhip_d3d11_window_from_layer, once Tezhip has it), and LoadLibraryA and GetProcAddress resolve d3d11.dll's and
 * dxgi.dll's entry points to Tezhip's, device creation through tezhip_suites_D3D11CreateDevice, which
 * asks for Tezhip's private feature level (tests/suites/README.md, "Policy"). */
#ifndef TEZHIP_SUITES_WINDOWS_H
#define TEZHIP_SUITES_WINDOWS_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* X3's D3D12 cases (TEZHIP_SUITES_D3D12): Tezhip's <tezhip/d3d12.h> first, which takes Microsoft's
 * DirectX-Headers (and its common headers) before Tezhip's D3D11 and DXGI declarations. Their GUIDs
 * are declared extern, so Tezhip's DEFINE_GUID defines them where INITGUID is (dxgi.c), not each
 * translation unit's own as below. */
#ifdef TEZHIP_SUITES_D3D12
#include "tezhip/d3d12.h"
#undef DEFINE_GUID
#endif
#include "tezhip/d3d11.h"
/* IID_Name, as Tezhip's header gives its own (it undefines its macro after use): the suites' own IIDs
 * (tests/suites/compat/tezhip_suites_d3d.h) and those generated from Wine's IDL files. */
#define TEZHIP_SUITES_IID(name, d1, d2, d3, b0, b1, b2, b3, b4, b5, b6, b7) \
    static const IID IID_##name __attribute__((unused)) = { d1, d2, d3, { b0, b1, b2, b3, b4, b5, b6, b7 } };

#define WINAPI
#define CDECL
#define interface struct   /* objbase.h's */
#define CALLBACK
#define APIENTRY
#define STDAPI HRESULT
#define __WINE_PRINTF_ATTR(fmt_index, first_arg) __attribute__((format(printf, fmt_index, first_arg)))
typedef void (*FARPROC)(void);
typedef uint8_t UINT8;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef int8_t INT8;
typedef int16_t INT16;
typedef int64_t INT64;
typedef struct tagVS_FIXEDFILEINFO { DWORD dwSignature, dwStrucVersion, dwFileVersionMS, dwFileVersionLS, dwProductVersionMS,
    dwProductVersionLS, dwFileFlagsMask, dwFileFlags, dwFileOS, dwFileType, dwFileSubtype, dwFileDateMS, dwFileDateLS; } VS_FIXEDFILEINFO;
typedef void *LPVOID;
typedef intptr_t LONG_PTR;
typedef void *HINSTANCE;
/* Events (win32.c): Tezhip signals a fence's through tezhip_d3d12_set_event_signal. */
HANDLE CreateEventA(void *attributes, BOOL manual_reset, BOOL initial, const char *name);
HANDLE CreateEventW(void *attributes, BOOL manual_reset, BOOL initial, const WCHAR *name);
BOOL SetEvent(HANDLE event);
BOOL ResetEvent(HANDLE event);
typedef void *HMENU;
#ifndef CONTAINING_RECORD
#define CONTAINING_RECORD(address, type, field) ((type *)((char *)(address) - offsetof(type, field)))
#endif
#define STD_OUTPUT_HANDLE ((DWORD)-11)
#define ENABLE_PROCESSED_OUTPUT 0x0001
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#define CP_ACP 0
#define WS_OVERLAPPEDWINDOW 0x00cf0000
#define WS_VISIBLE 0x10000000
#define WS_POPUP 0x80000000
#define WS_MINIMIZE 0x20000000
#define WS_MAXIMIZE 0x01000000
#define WS_CAPTION 0x00c00000
#define WS_EX_TOPMOST 0x00000008
#define CW_USEDEFAULT ((int)0x80000000)

/* The screen (the suites' one monitor, win32.c's tezhip_suites_describe_monitor): GetSystemMetrics' sizes, and
 * EnumDisplaySettingsW's modes, the current and registry ones its 1920 by 1080 at 32 bits and 60 Hz. Modes do not
 * change: ChangeDisplaySettingsExW takes the current one alone (DISP_CHANGE_BADMODE otherwise). */
#define SM_CXSCREEN 0
#define SM_CYSCREEN 1
#define SM_XVIRTUALSCREEN 76
#define SM_YVIRTUALSCREEN 77
#define SM_CXVIRTUALSCREEN 78
#define SM_CYVIRTUALSCREEN 79
int GetSystemMetrics(int index);
typedef struct _POINTL { LONG x; LONG y; } POINTL;
typedef struct _devicemodeW {
    WCHAR dmDeviceName[32];
    WORD dmSpecVersion, dmDriverVersion, dmSize, dmDriverExtra;
    DWORD dmFields;
    union {
        struct { short dmOrientation, dmPaperSize, dmPaperLength, dmPaperWidth, dmScale, dmCopies, dmDefaultSource, dmPrintQuality; };
        struct { POINTL dmPosition; DWORD dmDisplayOrientation; DWORD dmDisplayFixedOutput; };
    };
    short dmColor, dmDuplex, dmYResolution, dmTTOption, dmCollate;
    WCHAR dmFormName[32];
    WORD dmLogPixels;
    DWORD dmBitsPerPel, dmPelsWidth, dmPelsHeight;
    union { DWORD dmDisplayFlags; DWORD dmNup; };
    DWORD dmDisplayFrequency, dmICMMethod, dmICMIntent, dmMediaType, dmDitherType, dmReserved1, dmReserved2, dmPanningWidth, dmPanningHeight;
} DEVMODEW;
#define DM_POSITION 0x00000020
#define DM_DISPLAYORIENTATION 0x00000080
#define DM_BITSPERPEL 0x00040000
#define DM_PELSWIDTH 0x00080000
#define DM_PELSHEIGHT 0x00100000
#define DM_DISPLAYFLAGS 0x00200000
#define DM_DISPLAYFREQUENCY 0x00400000
#define ENUM_CURRENT_SETTINGS ((DWORD)-1)
#define ENUM_REGISTRY_SETTINGS ((DWORD)-2)
#define CDS_FULLSCREEN 0x00000004
#define DISP_CHANGE_SUCCESSFUL 0
#define DISP_CHANGE_BADMODE (-2)
BOOL EnumDisplaySettingsW(const WCHAR *device, DWORD mode, DEVMODEW *output);
LONG ChangeDisplaySettingsExW(const WCHAR *device, DEVMODEW *mode, HWND window, DWORD flags, void *parameter);

/* WIDL's and MIDL's C interfaces (vkd3d's dxcompiler.h): IUnknown is Tezhip's header's, each GUID
 * this translation unit's own (as Tezhip's header gives each IID), and vtables const
 * (CONST_VTABLE, which the D3D11 backend defines). */
#define __IUnknown_FWD_DEFINED__
#define __IUnknown_INTERFACE_DEFINED__
#define BEGIN_INTERFACE
#define END_INTERFACE
#define CONST_VTBL const
#define DEFINE_GUID(name, d1, d2, d3, b0, b1, b2, b3, b4, b5, b6, b7) \
    static const GUID name __attribute__((unused)) = { d1, d2, d3, { b0, b1, b2, b3, b4, b5, b6, b7 } }

/* windef.h's and guiddef.h's helpers; Win32's path bound. */
#ifndef min
#define min(a, b) (((a) < (b)) ? (a) : (b))
#endif
#ifndef max
#define max(a, b) (((a) > (b)) ? (a) : (b))
#endif
#define MAX_PATH 260
typedef uintptr_t WPARAM;
typedef intptr_t LPARAM;
typedef intptr_t LRESULT;
typedef unsigned char UCHAR;
typedef uint16_t USHORT;
typedef uint64_t ULONG64;
typedef uint64_t ULONGLONG;
typedef int32_t NTSTATUS;
static inline BOOL IsEqualGUID(const GUID *a, const GUID *b) { return !memcmp(a, b, sizeof(GUID)); }
#define IsEqualIID(a, b) IsEqualGUID(a, b)
/* Wide strings are Windows' 16-bit ones (X2's translation units build with -fshort-wchar, as Wine
 * builds its tests), so the C library's wide functions, which take 32-bit ones, are replaced. */
static inline size_t tezhip_suites_wcslen(const WCHAR *s) { size_t n = 0; while (s[n]) n++; return n; }
static inline int tezhip_suites_wcscmp(const WCHAR *a, const WCHAR *b) {
    while (*a && *a == *b) { a++; b++; }
    return (int)*a - (int)*b;
}
static inline WCHAR *tezhip_suites_wcscpy(WCHAR *d, const WCHAR *s) { WCHAR *r = d; while ((*d++ = *s++)) {} return r; }
#define wcslen tezhip_suites_wcslen
#define wcscmp tezhip_suites_wcscmp
#define wcscpy tezhip_suites_wcscpy
#define lstrlenW(s) ((int)tezhip_suites_wcslen(s))
#define lstrcmpW tezhip_suites_wcscmp
/* X2: whether START_TEST's test `test` runs: every test without TEZHIP_SUITES_TEST, else the one it
 * names (tests/suites/wine/adapt.py makes START_TEST ask). */
int tezhip_suites_selected(const char *test);

/* __declspec (dllimport and the like) means nothing for a macOS link. */
#define __declspec(x)
#define E_ABORT ((HRESULT)0x80004004)
#define INFINITE 0xffffffffu
#define FORMAT_MESSAGE_FROM_SYSTEM 0x00001000
typedef uintptr_t ULONG_PTR;
typedef int64_t LONG64;
static inline BOOL _BitScanReverse(ULONG *index, ULONG mask) {
    if (!mask) return 0;
    *index = 31u - (ULONG)__builtin_clz(mask);
    return 1;
}
/* Declared, not defined: vkd3d's private vkd3d_common.h holds inline locks and condition variables
 * over these for its libraries, which the suites never call; a call would fail to link rather than
 * run anything of the suites'. */
typedef struct _RTL_CRITICAL_SECTION { void *DebugInfo; LONG LockCount; LONG RecursionCount; HANDLE OwningThread; HANDLE LockSemaphore;
    ULONG_PTR SpinCount; } CRITICAL_SECTION;
typedef struct _RTL_CONDITION_VARIABLE { void *Ptr; } CONDITION_VARIABLE;
void InitializeCriticalSection(CRITICAL_SECTION *section);
void EnterCriticalSection(CRITICAL_SECTION *section);
void LeaveCriticalSection(CRITICAL_SECTION *section);
void DeleteCriticalSection(CRITICAL_SECTION *section);
void InitializeConditionVariable(CONDITION_VARIABLE *condition);
void WakeConditionVariable(CONDITION_VARIABLE *condition);
void WakeAllConditionVariable(CONDITION_VARIABLE *condition);
BOOL SleepConditionVariableCS(CONDITION_VARIABLE *condition, CRITICAL_SECTION *section, DWORD milliseconds);
DWORD FormatMessageA(DWORD flags, const void *source, DWORD message, DWORD language, char *buffer, DWORD size, void *arguments);

/* The interlocked operations, sequentially consistent as Windows' are. */
static inline LONG InterlockedAdd(LONG volatile *x, LONG v) { return __atomic_add_fetch(x, v, __ATOMIC_SEQ_CST); }
static inline LONG64 InterlockedAdd64(LONG64 volatile *x, LONG64 v) { return __atomic_add_fetch(x, v, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedIncrement(LONG volatile *x) { return __atomic_add_fetch(x, 1, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedDecrement(LONG volatile *x) { return __atomic_sub_fetch(x, 1, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedExchange(LONG volatile *x, LONG v) { return __atomic_exchange_n(x, v, __ATOMIC_SEQ_CST); }
static inline void *InterlockedExchangePointer(void *volatile *x, void *v) { return __atomic_exchange_n(x, v, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedCompareExchange(LONG volatile *x, LONG v, LONG expected) {
    __atomic_compare_exchange_n(x, &expected, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return expected;
}
static inline void *InterlockedCompareExchangePointer(void *volatile *x, void *v, void *expected) {
    __atomic_compare_exchange_n(x, &expected, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return expected;
}

/* Threads' last error, TLS, mutexes (recursive, as Windows'), waits on them, time, the
 * environment and the process heap (tests/suites/compat/win32.c). There are no child processes:
 * CreateProcessA fails, so a test that needs one fails or skips by its own rule. */
#define WAIT_OBJECT_0 0u
#define WAIT_ABANDONED 0x80u
#define WAIT_TIMEOUT 258u
#define WAIT_FAILED 0xffffffffu
#define TLS_OUT_OF_INDEXES 0xffffffffu
#define HEAP_ZERO_MEMORY 0x8
#define SEM_FAILCRITICALERRORS 0x0001
#define SEM_NOGPFAULTERRORBOX 0x0002
#define EXCEPTION_EXECUTE_HANDLER 1
#define EXCEPTION_CONTINUE_SEARCH 0
typedef struct _EXCEPTION_RECORD { DWORD ExceptionCode; DWORD ExceptionFlags; struct _EXCEPTION_RECORD *ExceptionRecord; void *ExceptionAddress;
    DWORD NumberParameters; ULONG_PTR ExceptionInformation[15]; } EXCEPTION_RECORD;
typedef struct _EXCEPTION_POINTERS { EXCEPTION_RECORD *ExceptionRecord; void *ContextRecord; } EXCEPTION_POINTERS;
typedef LONG (*LPTOP_LEVEL_EXCEPTION_FILTER)(EXCEPTION_POINTERS *exception);
typedef struct _PROCESS_INFORMATION { HANDLE hProcess; HANDLE hThread; DWORD dwProcessId; DWORD dwThreadId; } PROCESS_INFORMATION;
typedef struct _STARTUPINFOA { DWORD cb; char *lpReserved; char *lpDesktop; char *lpTitle; DWORD dwX, dwY, dwXSize, dwYSize, dwXCountChars,
    dwYCountChars, dwFillAttribute, dwFlags; WORD wShowWindow, cbReserved2; BYTE *lpReserved2; HANDLE hStdInput, hStdOutput, hStdError; } STARTUPINFOA;
typedef uintptr_t DWORD_PTR;
typedef struct _SYSTEM_INFO { union { DWORD dwOemId; struct { WORD wProcessorArchitecture; WORD wReserved; }; }; DWORD dwPageSize;
    void *lpMinimumApplicationAddress; void *lpMaximumApplicationAddress; DWORD_PTR dwActiveProcessorMask; DWORD dwNumberOfProcessors;
    DWORD dwProcessorType; DWORD dwAllocationGranularity; WORD wProcessorLevel; WORD wProcessorRevision; } SYSTEM_INFO;
typedef DWORD (*LPTHREAD_START_ROUTINE)(void *parameter);
void GetSystemInfo(SYSTEM_INFO *info);
/* Threads, joined by a wait on their handles. */
HANDLE CreateThread(void *attributes, SIZE_T stack, LPTHREAD_START_ROUTINE start, void *parameter, DWORD flags, DWORD *id);
DWORD WaitForMultipleObjects(DWORD count, const HANDLE *handles, BOOL all, DWORD milliseconds);
DWORD GetLastError(void);
void SetLastError(DWORD error);
DWORD TlsAlloc(void);
void *TlsGetValue(DWORD index);
BOOL TlsSetValue(DWORD index, void *value);
HANDLE CreateMutexA(void *attributes, BOOL owned, const char *name);
BOOL ReleaseMutex(HANDLE mutex);
DWORD WaitForSingleObject(HANDLE handle, DWORD milliseconds);
BOOL CloseHandle(HANDLE handle);
DWORD GetCurrentProcessId(void);
/* Shared resources' handles (Wine's test_shared_resource): Tezhip's NT handles are its own, which
 * CloseHandle closes through tezhip_d3d11_close_handle; DuplicateHandle and NtQueryObject know nothing
 * of them, as no Win32 layer of the suites' owns such objects. */
#define GENERIC_ALL 0x10000000u
#define DUPLICATE_SAME_ACCESS 2u
HANDLE GetCurrentProcess(void);
BOOL DuplicateHandle(HANDLE source_process, HANDLE source, HANDLE target_process, HANDLE *target, DWORD access, BOOL inherit,
    DWORD options);
typedef struct { USHORT Length; USHORT MaximumLength; WCHAR *Buffer; } UNICODE_STRING;
typedef struct { UNICODE_STRING TypeName; ULONG Reserved[22]; } OBJECT_TYPE_INFORMATION;
typedef enum { ObjectBasicInformation, ObjectNameInformation, ObjectTypeInformation } OBJECT_INFORMATION_CLASS;
LONG NtQueryObject(HANDLE handle, OBJECT_INFORMATION_CLASS kind, void *buffer, ULONG length, ULONG *written);
DWORD GetCurrentThreadId(void);
DWORD GetTickCount(void);
void Sleep(DWORD milliseconds);
/* X8's: the performance counter, in nanoseconds, and winnt.h's ZeroMemory and UINT_PTR. */
BOOL QueryPerformanceCounter(LARGE_INTEGER *count);
BOOL QueryPerformanceFrequency(LARGE_INTEGER *frequency);
#define ZeroMemory(destination, length) memset((destination), 0, (length))
typedef uintptr_t UINT_PTR;
DWORD GetEnvironmentVariableA(const char *name, char *buffer, DWORD size);
UINT SetErrorMode(UINT mode);
LPTOP_LEVEL_EXCEPTION_FILTER SetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER filter);
void ExitProcess(UINT code) __attribute__((noreturn));
BOOL CreateProcessA(const char *application, char *command, void *process_attributes, void *thread_attributes, BOOL inherit, DWORD flags,
    void *environment, const char *directory, STARTUPINFOA *startup, PROCESS_INFORMATION *information);
BOOL GetExitCodeProcess(HANDLE process, DWORD *code);
HANDLE GetProcessHeap(void);
void *HeapAlloc(HANDLE heap, DWORD flags, SIZE_T size);
void *HeapReAlloc(HANDLE heap, DWORD flags, void *memory, SIZE_T size);
BOOL HeapFree(HANDLE heap, DWORD flags, void *memory);
intptr_t _get_osfhandle(int fd);

#define TRUE 1
#define FALSE 0
/* A window here has no frame: its rectangle is its client area's. */
BOOL SetRect(RECT *rect, int left, int top, int right, int bottom);
BOOL AdjustWindowRect(RECT *rect, DWORD style, BOOL menu);
HANDLE GetStdHandle(DWORD handle);
BOOL GetConsoleMode(HANDLE console, DWORD *mode);
BOOL SetConsoleMode(HANDLE console, DWORD mode);
void OutputDebugStringA(const char *text);
int WideCharToMultiByte(UINT code_page, DWORD flags, const WCHAR *wide, int wide_count, char *out, int out_size, const char *default_char,
    BOOL *used_default);
HMODULE GetModuleHandleA(const char *name);
HMODULE LoadLibraryA(const char *name);
FARPROC GetProcAddress(HMODULE module, const char *name);
BOOL FreeLibrary(HMODULE module);
BOOL PtInRect(const RECT *rect, POINT point);
BOOL EqualRect(const RECT *a, const RECT *b);
BOOL SetRectEmpty(RECT *rect);
/* The window's client area: its layer's size in pixels (bounds times contentsScale, as Tezhip takes a
 * window's size: native/presentation.m), at the origin. */
BOOL GetClientRect(HWND window, RECT *rect);
#define LOWORD(l) ((WORD)((uintptr_t)(l) & 0xffff))
#define HIWORD(l) ((WORD)(((uintptr_t)(l) >> 16) & 0xffff))
#define CreateWindowW(class_name, title, style, x, y, width, height, parent, menu, instance, parameter) \
    CreateWindowA(NULL, NULL, style, x, y, width, height, parent, menu, instance, parameter)
HWND CreateWindowA(const char *class_name, const char *title, DWORD style, int x, int y, int width, int height, HWND parent, HMENU menu,
    HINSTANCE instance, void *parameter);
BOOL DestroyWindow(HWND window);
/* Windows are offscreen layers: showing or hiding one changes nothing Tezhip sees; it answers whether
 * the window was visible, which every window of the suites' is. */
#define SW_HIDE 0
#define SW_SHOW 5
#define SW_SHOWNORMAL 1
#define SW_NORMAL 1
#define SW_SHOWMINIMIZED 2
#define SW_MAXIMIZE 3
#define SW_MINIMIZE 6
#define SW_RESTORE 9
BOOL ShowWindow(HWND window, int command);
typedef BOOL (CALLBACK *WNDENUMPROC)(HWND window, LPARAM parameter);
BOOL EnumWindows(WNDENUMPROC proc, LPARAM parameter);
DWORD GetWindowThreadProcessId(HWND window, DWORD *process);
HWND GetDesktopWindow(void);
/* Every HRESULT method call of the generated macros (tezhip_suites_cobjmacros.h) passes through
 * this, which returns `result` unchanged; a failure is reported on stdout as "tezhip-suites: <call>
 * returned 0x<result>", with, the first time, why the suites' device was removed
 * (tezhip_d3d11_device_removed_detail, where Tezhip has it); before it, the commands Tezhip dropped since the last
 * report (tezhip_d3d11_device_dropped). */
HRESULT tezhip_suites_hr(HRESULT result, const char *call);
/* d3d11.dll's D3D11CreateDevice and D3D11CreateDeviceAndSwapChain for the suites: Tezhip's, at its
 * private level, which stands for 11_0 (compat/win32.c, tests/suites/README.md "Policy"). */
D3D_FEATURE_LEVEL tezhip_suites_feature_level(D3D_FEATURE_LEVEL level);
D3D_FEATURE_LEVEL tezhip_suites_device_feature_level(void *device, D3D_FEATURE_LEVEL level);
HRESULT tezhip_suites_D3D11CreateDevice(IDXGIAdapter *adapter, D3D_DRIVER_TYPE driver_type, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL *levels, UINT level_count, UINT sdk_version, ID3D11Device **device, D3D_FEATURE_LEVEL *level,
    ID3D11DeviceContext **context);
HRESULT tezhip_suites_D3D11CreateDeviceAndSwapChain(IDXGIAdapter *adapter, D3D_DRIVER_TYPE driver_type, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL *levels, UINT level_count, UINT sdk_version, const DXGI_SWAP_CHAIN_DESC *swapchain_desc, IDXGISwapChain **swapchain,
    ID3D11Device **device, D3D_FEATURE_LEVEL *level, ID3D11DeviceContext **context);
#endif
