/* Tezhip's stand-ins for the Windows SDK headers that Microsoft's IDL-generated headers include
 * (rpc.h, rpcndr.h, unknwn.h, oaidl.h, ocidl.h, winapifamily.h), for DirectX-Headers' d3d12.h,
 * d3dcommon.h, dxgicommon.h and dxgiformat.h over Tezhip's base types (tezhip/win32.h). This
 * directory takes the place of DirectX-Headers' WSL stubs on the include path: unlike theirs, an
 * HWND is a pointer and WCHAR UTF-16, as Tezhip's DXGI lays them out (<tezhip/d3d12.h>). They
 * declare what the generated headers use: MIDL's and COM's macros, the integer types, and SAL
 * annotations, which annotate nothing here. */
#pragma once
#include "../win32.h"

#define __RPCNDR_H_VERSION__ 500
#ifndef RPC_NO_WINDOWS_H
#define RPC_NO_WINDOWS_H
#endif
#ifndef COM_NO_WINDOWS_H
#define COM_NO_WINDOWS_H
#endif
/* Vtables are const only where a program asks (CONST_VTABLE), as with the SDK's headers. */
#ifdef CONST_VTABLE
#define CONST_VTBL const
#else
#define CONST_VTBL
#endif
#define MIDL_INTERFACE(x) struct
#ifndef interface
#define interface struct
#endif
#define DECLSPEC_UUID(x)
#define DECLSPEC_NOVTABLE
#define DECLSPEC_SELECTANY
#define BEGIN_INTERFACE
#define END_INTERFACE
#ifdef __cplusplus
#define EXTERN_C extern "C"
#else
#define EXTERN_C extern
#endif
#define WINAPI
#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#define __stdcall
#define __cdecl
#define STDAPICALLTYPE
#define STDAPI EXTERN_C HRESULT STDAPICALLTYPE
/* With INITGUID, a translation unit defines the GUIDs it declares, as on Windows. */
#ifndef DEFINE_GUID
#if defined(INITGUID) && defined(__cplusplus)
#define DEFINE_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
    EXTERN_C const GUID name = { l, w1, w2, { b1, b2, b3, b4, b5, b6, b7, b8 } }
#elif defined(INITGUID)
#define DEFINE_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
    const GUID name = { l, w1, w2, { b1, b2, b3, b4, b5, b6, b7, b8 } }
#else
#define DEFINE_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) EXTERN_C const GUID name
#endif
#endif
/* Interfaces declared by hand (d3dcommon.h's ID3DInclude): a C++ class, or a C structure and
 * vtable whose methods take the interface (INTERFACE) first. */
#if defined(__cplusplus) && !defined(CINTERFACE)
#define DECLARE_INTERFACE(iface) struct iface
#define DECLARE_INTERFACE_(iface, base) struct iface : public base
#define STDMETHOD(method) virtual HRESULT STDMETHODCALLTYPE method
#define STDMETHOD_(type, method) virtual type STDMETHODCALLTYPE method
#define PURE = 0
#define THIS_
#define THIS void
#else
#define DECLARE_INTERFACE(iface) \
    typedef struct iface { const struct iface##Vtbl *lpVtbl; } iface; typedef struct iface##Vtbl iface##Vtbl; \
    struct iface##Vtbl
#define DECLARE_INTERFACE_(iface, base) DECLARE_INTERFACE(iface)
#define STDMETHOD(method) HRESULT (STDMETHODCALLTYPE *method)
#define STDMETHOD_(type, method) type (STDMETHODCALLTYPE *method)
#define PURE
#define THIS_ INTERFACE *This,
#define THIS INTERFACE *This
#endif

/* Bitwise operators of a flags enumeration: C++ needs them, C has them. */
#ifdef __cplusplus
#define DEFINE_ENUM_FLAG_OPERATORS(type) \
    extern "C++" { \
    inline constexpr type operator|(type a, type b) { return type(((__underlying_type(type))a) | ((__underlying_type(type))b)); } \
    inline constexpr type operator&(type a, type b) { return type(((__underlying_type(type))a) & ((__underlying_type(type))b)); } \
    inline constexpr type operator^(type a, type b) { return type(((__underlying_type(type))a) ^ ((__underlying_type(type))b)); } \
    inline constexpr type operator~(type a) { return type(~((__underlying_type(type))a)); } \
    inline type &operator|=(type &a, type b) { return a = a | b; } \
    inline type &operator&=(type &a, type b) { return a = a & b; } \
    inline type &operator^=(type &a, type b) { return a = a ^ b; } \
    }
#else
#define DEFINE_ENUM_FLAG_OPERATORS(type)
#endif

#ifdef __cplusplus
extern "C" {
#endif
typedef int8_t INT8;
typedef uint16_t UINT16;
typedef int16_t INT16;
typedef uint32_t UINT32;
typedef int32_t INT32;
typedef int64_t INT64;
typedef intptr_t LONG_PTR;
typedef uintptr_t ULONG_PTR;
typedef void *RPC_IF_HANDLE;
typedef void *LPVOID;
typedef const void *LPCVOID;
typedef GUID UUID;
typedef GUID CLSID;
#if defined(__cplusplus) && !defined(CINTERFACE)
typedef const GUID &REFCLSID;
#else
typedef const GUID *REFCLSID;
#endif
typedef struct _SECURITY_ATTRIBUTES { DWORD nLength; void *lpSecurityDescriptor; BOOL bInheritHandle; } SECURITY_ATTRIBUTES;
#ifdef __cplusplus
}
#endif

#define _In_
#define _In_opt_
#define _In_z_
#define _Out_
#define _Out_opt_
#define _Inout_
#define _Inout_opt_
#define _COM_Outptr_
#define _COM_Outptr_opt_
#define _Outptr_opt_result_maybenull_
#define _In_reads_(...)
#define _In_reads_opt_(...)
#define _In_reads_bytes_(...)
#define _In_reads_bytes_opt_(...)
#define _In_range_(...)
#define _In_count_(...)
#define _In_opt_count_(...)
#define _Out_writes_(...)
#define _Out_writes_opt_(...)
#define _Out_writes_bytes_(...)
#define _Out_writes_bytes_opt_(...)
#define _Inout_updates_bytes_(...)
#define _Field_size_(...)
#define _Field_size_full_(...)
#define _Field_size_bytes_full_(...)
#define _Field_size_bytes_full_opt_(...)
#define _Outptr_opt_result_bytebuffer_(...)
#define _Always_(...)
#define _Inexpressible_(...)
