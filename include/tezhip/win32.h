#ifndef TEZHIP_WIN32_H
#define TEZHIP_WIN32_H
/* The Win32 and COM base types of Tezhip's Direct3D headers, with Windows' widths on LP64 targets:
 * 32-bit HRESULT, LONG and ULONG, UTF-16 WCHAR, pointer-sized handles (an HWND is a Tezhip window
 * token). <tezhip/d3d11.h> and <tezhip/d3d12.h> share them; <tezhip/d3d12.h> lays Microsoft's
 * DirectX-Headers over them through Tezhip's stand-ins for the SDK headers (include/tezhip/stubs). */
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* 32-bit Windows programs call Direct3D as Windows does there, and its structures are packed to 4 bytes. */
#if defined(_WIN32) && defined(__i386__)
#define STDMETHODCALLTYPE __stdcall
#define TEZHIP_WINAPI __stdcall
#else
#define STDMETHODCALLTYPE
#define TEZHIP_WINAPI
#endif

typedef int32_t HRESULT;
typedef int32_t LONG;
typedef uint32_t ULONG;
typedef int32_t INT;
typedef uint32_t UINT;
typedef int32_t BOOL;
typedef uint8_t BYTE;
typedef uint16_t WORD;
typedef uint32_t DWORD;
typedef uint64_t UINT64;
typedef float FLOAT;
typedef size_t SIZE_T;
typedef void *HANDLE;
typedef void *HMODULE;
/* Windows' wchar_t in C++ built with 16-bit wide characters (-fshort-wchar), so L"" strings are
 * WCHAR strings as on Windows; otherwise a 16-bit integer of the same layout. */
#if defined(__cplusplus) && defined(__SIZEOF_WCHAR_T__) && __SIZEOF_WCHAR_T__ == 2
typedef wchar_t WCHAR;
#else
typedef uint16_t WCHAR;
#endif
typedef int64_t LONGLONG;
typedef struct HWND__ *HWND;
typedef struct HMONITOR__ *HMONITOR;
typedef struct HDC__ *HDC;

typedef union LARGE_INTEGER { struct { DWORD LowPart; LONG HighPart; }; struct { DWORD LowPart; LONG HighPart; } u; LONGLONG QuadPart; } LARGE_INTEGER;
typedef char *LPSTR;
typedef const char *LPCSTR;
typedef const WCHAR *LPCWSTR;

typedef struct GUID { uint32_t Data1; uint16_t Data2; uint16_t Data3; uint8_t Data4[8]; } GUID;
typedef GUID IID;
/* In C++ (unless CINTERFACE) interfaces are classes (generated at the end) and IIDs pass by
 * reference, as in Windows' headers; the calling ABI is the same. */
#if defined(__cplusplus) && !defined(CINTERFACE)
typedef const IID &REFIID;
typedef const GUID &REFGUID;
#else
typedef const IID *REFIID;
typedef const GUID *REFGUID;
#endif
typedef uint8_t UINT8;
typedef uint16_t UINT16;

#define S_OK ((HRESULT)0)
#define S_FALSE ((HRESULT)1)
#define E_NOTIMPL ((HRESULT)0x80004001)
#define E_NOINTERFACE ((HRESULT)0x80004002)
#define E_POINTER ((HRESULT)0x80004003)
#define E_FAIL ((HRESULT)0x80004005)
#define E_UNEXPECTED ((HRESULT)0x8000FFFF)
#define E_OUTOFMEMORY ((HRESULT)0x8007000E)
#define E_INVALIDARG ((HRESULT)0x80070057)
#define E_ACCESSDENIED ((HRESULT)0x80070005)
#define SUCCEEDED(hr) (((HRESULT)(hr)) >= 0)
#define FAILED(hr) (((HRESULT)(hr)) < 0)

typedef struct RECT { LONG left; LONG top; LONG right; LONG bottom; } RECT;
/* Win32's security attributes, which IDXGIResource1::CreateSharedHandle takes by pointer (and Tezhip ignores): declared
 * alone, so a program's own definition (or D3D12's stubs, rpcndr.h) completes it. */
typedef struct _SECURITY_ATTRIBUTES SECURITY_ATTRIBUTES;
typedef struct POINT { LONG x; LONG y; } POINT;
typedef struct LUID {
    DWORD LowPart;
    LONG HighPart;
} LUID;

#if defined(__cplusplus) && !defined(CINTERFACE)
#define TEZHIP_D11_INTERFACE(name, base) struct name;
#else
#define TEZHIP_D11_INTERFACE(name, base) typedef struct name name; struct name { const struct name##Vtbl *lpVtbl; };
#endif
#define TEZHIP_D11_IID(name, d1, d2, d3, b0, b1, b2, b3, b4, b5, b6, b7) \
    static const IID IID_##name __attribute__((unused)) = { d1, d2, d3, { b0, b1, b2, b3, b4, b5, b6, b7 } };

TEZHIP_D11_INTERFACE(IUnknown, )
TEZHIP_D11_IID(IUnknown, 0x00000000, 0x0000, 0x0000, 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46)
typedef struct IUnknownVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IUnknown *This, REFIID riid, void **ppvObject);
    ULONG (STDMETHODCALLTYPE *AddRef)(IUnknown *This);
    ULONG (STDMETHODCALLTYPE *Release)(IUnknown *This);
} IUnknownVtbl;

/* With COBJMACROS, IUnknown's methods as macros, as Windows' unknwn.h gives them in C. */
#if defined(COBJMACROS) && (!defined(__cplusplus) || defined(CINTERFACE))
#define IUnknown_QueryInterface(This, riid, ppvObject) ((This)->lpVtbl->QueryInterface(This, riid, ppvObject))
#define IUnknown_AddRef(This) ((This)->lpVtbl->AddRef(This))
#define IUnknown_Release(This) ((This)->lpVtbl->Release(This))
#endif

#ifdef __cplusplus
}
#endif
/* In C++ (unless CINTERFACE) interfaces are classes, as in Windows' headers, and __uuidof names
 * an interface's IID through tezhip_uuid, which each header specializes for its interfaces. */
#if defined(__cplusplus) && !defined(CINTERFACE)
struct IUnknown {
    virtual HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppvObject) = 0;
    virtual ULONG STDMETHODCALLTYPE AddRef() = 0;
    virtual ULONG STDMETHODCALLTYPE Release() = 0;
};
template <typename T> struct tezhip_uuid;
template <> struct tezhip_uuid<IUnknown> { static const IID &value() { return IID_IUnknown; } };
#if !defined(_MSC_VER) && !defined(__uuidof)
#define __uuidof(type) (tezhip_uuid<__typeof__(type)>::value())
#endif
#endif
#endif
