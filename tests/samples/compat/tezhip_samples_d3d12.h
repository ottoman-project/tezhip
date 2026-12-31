/* Tezhip's D3D12 sample gate (tests/samples/README.md, "D3D12"): the rest of <windows.h> that
 * DirectX-Graphics-Samples' D3D12 apps use, which <windows.h> includes at its end when
 * TEZHIP_SAMPLES_D3D12 is defined, so every sample header finds it declared whatever their order.
 * - Direct3D 12 is DirectX-Headers' (through Tezhip's <tezhip/d3d12.h>), with __uuidof for its
 *   interfaces (Tezhip's tezhip_uuid, which DirectX-Headers' MIDL_INTERFACE stubs leave out),
 *   and d3dx12 (the Agility SDK's include/d3dx12/d3dx12.h and the older d3dx12.h are its own).
 * - D3D12CreateDevice takes feature level 11_0 and below as 11_0 on Metal and as
 *   Tezhip's private level on host Vulkan, as the external suites' device shim does (README, "Feature level").
 * - Wide strings: the samples keep paths and titles in std::wstring, which needs the C library's
 *   wchar_t, so they build without -fshort-wchar; DirectX-Headers' and Tezhip's structures keep
 *   UTF-16 WCHAR. Past the headers, at this file's end, WCHAR and its pointers name wchar_t, as the
 *   samples' own code expects. The wide functions they call (window titles, files, the shader
 *   compiler) take wchar_t already. */
#ifndef TEZHIP_SAMPLES_D3D12_EXTRA_H
#define TEZHIP_SAMPLES_D3D12_EXTRA_H
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include "d3d11.h"

#define TEZHIP_SAMPLES_UUID(type) \
    template <> struct tezhip_uuid<type> { static const IID &value() { return IID_##type; } };
TEZHIP_SAMPLES_UUID(ID3D12ApplicationIdentity)
TEZHIP_SAMPLES_UUID(ID3D12CommandAllocator)
TEZHIP_SAMPLES_UUID(ID3D12CommandList)
TEZHIP_SAMPLES_UUID(ID3D12CommandListAsyncCommands)
TEZHIP_SAMPLES_UUID(ID3D12CommandListFenceBarriers)
TEZHIP_SAMPLES_UUID(ID3D12CommandQueue)
TEZHIP_SAMPLES_UUID(ID3D12CommandQueue1)
TEZHIP_SAMPLES_UUID(ID3D12CommandSignature)
TEZHIP_SAMPLES_UUID(ID3D12DSRDeviceFactory)
TEZHIP_SAMPLES_UUID(ID3D12DescriptorHeap)
TEZHIP_SAMPLES_UUID(ID3D12Device)
TEZHIP_SAMPLES_UUID(ID3D12Device1)
TEZHIP_SAMPLES_UUID(ID3D12Device10)
TEZHIP_SAMPLES_UUID(ID3D12Device11)
TEZHIP_SAMPLES_UUID(ID3D12Device12)
TEZHIP_SAMPLES_UUID(ID3D12Device13)
TEZHIP_SAMPLES_UUID(ID3D12Device14)
TEZHIP_SAMPLES_UUID(ID3D12Device15)
TEZHIP_SAMPLES_UUID(ID3D12Device2)
TEZHIP_SAMPLES_UUID(ID3D12Device3)
TEZHIP_SAMPLES_UUID(ID3D12Device4)
TEZHIP_SAMPLES_UUID(ID3D12Device5)
TEZHIP_SAMPLES_UUID(ID3D12Device6)
TEZHIP_SAMPLES_UUID(ID3D12Device7)
TEZHIP_SAMPLES_UUID(ID3D12Device8)
TEZHIP_SAMPLES_UUID(ID3D12Device9)
TEZHIP_SAMPLES_UUID(ID3D12DeviceApiExtensions)
TEZHIP_SAMPLES_UUID(ID3D12DeviceChild)
TEZHIP_SAMPLES_UUID(ID3D12DeviceConfiguration)
TEZHIP_SAMPLES_UUID(ID3D12DeviceConfiguration1)
TEZHIP_SAMPLES_UUID(ID3D12DeviceFactory)
TEZHIP_SAMPLES_UUID(ID3D12DevicePreview)
TEZHIP_SAMPLES_UUID(ID3D12DeviceRemovedExtendedData)
TEZHIP_SAMPLES_UUID(ID3D12DeviceRemovedExtendedData1)
TEZHIP_SAMPLES_UUID(ID3D12DeviceRemovedExtendedData2)
TEZHIP_SAMPLES_UUID(ID3D12DeviceRemovedExtendedDataSettings)
TEZHIP_SAMPLES_UUID(ID3D12DeviceRemovedExtendedDataSettings1)
TEZHIP_SAMPLES_UUID(ID3D12DeviceRemovedExtendedDataSettings2)
TEZHIP_SAMPLES_UUID(ID3D12DeviceStatistics)
TEZHIP_SAMPLES_UUID(ID3D12DeviceTools)
TEZHIP_SAMPLES_UUID(ID3D12DeviceTools1)
TEZHIP_SAMPLES_UUID(ID3D12DeviceTools2)
TEZHIP_SAMPLES_UUID(ID3D12Extension)
TEZHIP_SAMPLES_UUID(ID3D12Fence)
TEZHIP_SAMPLES_UUID(ID3D12Fence1)
TEZHIP_SAMPLES_UUID(ID3D12GBVDiagnostics)
TEZHIP_SAMPLES_UUID(ID3D12GraphicsCommandList)
TEZHIP_SAMPLES_UUID(ID3D12GraphicsCommandList1)
TEZHIP_SAMPLES_UUID(ID3D12GraphicsCommandList10)
TEZHIP_SAMPLES_UUID(ID3D12GraphicsCommandList11)
TEZHIP_SAMPLES_UUID(ID3D12GraphicsCommandList2)
TEZHIP_SAMPLES_UUID(ID3D12GraphicsCommandList3)
TEZHIP_SAMPLES_UUID(ID3D12GraphicsCommandList4)
TEZHIP_SAMPLES_UUID(ID3D12GraphicsCommandList5)
TEZHIP_SAMPLES_UUID(ID3D12GraphicsCommandList6)
TEZHIP_SAMPLES_UUID(ID3D12GraphicsCommandList7)
TEZHIP_SAMPLES_UUID(ID3D12GraphicsCommandList8)
TEZHIP_SAMPLES_UUID(ID3D12GraphicsCommandList9)
TEZHIP_SAMPLES_UUID(ID3D12GraphicsCommandListPreview)
TEZHIP_SAMPLES_UUID(ID3D12GuidTextureLayoutDevice)
TEZHIP_SAMPLES_UUID(ID3D12GuidTextureLayoutResource)
TEZHIP_SAMPLES_UUID(ID3D12Heap)
TEZHIP_SAMPLES_UUID(ID3D12Heap1)
TEZHIP_SAMPLES_UUID(ID3D12LifetimeOwner)
TEZHIP_SAMPLES_UUID(ID3D12LifetimeTracker)
TEZHIP_SAMPLES_UUID(ID3D12MetaCommand)
TEZHIP_SAMPLES_UUID(ID3D12Object)
TEZHIP_SAMPLES_UUID(ID3D12Pageable)
TEZHIP_SAMPLES_UUID(ID3D12PageableTools)
TEZHIP_SAMPLES_UUID(ID3D12PipelineLibrary)
TEZHIP_SAMPLES_UUID(ID3D12PipelineLibrary1)
TEZHIP_SAMPLES_UUID(ID3D12PipelineState)
TEZHIP_SAMPLES_UUID(ID3D12PipelineState1)
TEZHIP_SAMPLES_UUID(ID3D12ProtectedResourceSession)
TEZHIP_SAMPLES_UUID(ID3D12ProtectedResourceSession1)
TEZHIP_SAMPLES_UUID(ID3D12ProtectedSession)
TEZHIP_SAMPLES_UUID(ID3D12QueryHeap)
TEZHIP_SAMPLES_UUID(ID3D12Resource)
TEZHIP_SAMPLES_UUID(ID3D12Resource1)
TEZHIP_SAMPLES_UUID(ID3D12Resource2)
TEZHIP_SAMPLES_UUID(ID3D12RootSignature)
TEZHIP_SAMPLES_UUID(ID3D12RootSignature1)
TEZHIP_SAMPLES_UUID(ID3D12RootSignatureDeserializer)
TEZHIP_SAMPLES_UUID(ID3D12RuntimeValidationControl)
TEZHIP_SAMPLES_UUID(ID3D12SDKConfiguration)
TEZHIP_SAMPLES_UUID(ID3D12SDKConfiguration1)
TEZHIP_SAMPLES_UUID(ID3D12ShaderCacheSession)
TEZHIP_SAMPLES_UUID(ID3D12StateObject)
TEZHIP_SAMPLES_UUID(ID3D12StateObjectDatabase)
TEZHIP_SAMPLES_UUID(ID3D12StateObjectDatabase1)
TEZHIP_SAMPLES_UUID(ID3D12StateObjectDatabaseCapture)
TEZHIP_SAMPLES_UUID(ID3D12StateObjectDatabaseFactory)
TEZHIP_SAMPLES_UUID(ID3D12StateObjectDatabaseFactory1)
TEZHIP_SAMPLES_UUID(ID3D12StateObjectProperties)
TEZHIP_SAMPLES_UUID(ID3D12StateObjectProperties1)
TEZHIP_SAMPLES_UUID(ID3D12StateObjectProperties2)
TEZHIP_SAMPLES_UUID(ID3D12SwapChainAssistant)
TEZHIP_SAMPLES_UUID(ID3D12Tools)
TEZHIP_SAMPLES_UUID(ID3D12Tools1)
TEZHIP_SAMPLES_UUID(ID3D12Tools2)
TEZHIP_SAMPLES_UUID(ID3D12VersionedRootSignatureDeserializer)
TEZHIP_SAMPLES_UUID(ID3D12VirtualizationGuestDevice)
TEZHIP_SAMPLES_UUID(ID3D12WorkGraphProperties)
TEZHIP_SAMPLES_UUID(ID3D12WorkGraphProperties1)
#undef TEZHIP_SAMPLES_UUID
#define _uuidof __uuidof

inline HRESULT tezhip_samples_D3D12CreateDevice(IUnknown *adapter, D3D_FEATURE_LEVEL level, REFIID riid, void **device) {
    // 11_0 for real on Metal; Tezhip's private level on host Vulkan.
    const char *target = std::getenv("TEZHIP_D3D12_TARGET");
    const bool metal = !target || std::strcmp(target, "metal") == 0;
    const D3D_FEATURE_LEVEL eleven = metal ? D3D_FEATURE_LEVEL_11_0 : TEZHIP_D3D12_FEATURE_LEVEL;
    return D3D12CreateDevice(adapter, level <= D3D_FEATURE_LEVEL_11_0 ? eleven : level, riid, device);
}
#define D3D12CreateDevice tezhip_samples_D3D12CreateDevice

/* What d3dx12 takes from Win32: GUIDs compared, the process heap, and an analyzer hint. */
inline bool operator==(const GUID &a, const GUID &b) { return std::memcmp(&a, &b, sizeof a) == 0; }
inline bool operator!=(const GUID &a, const GUID &b) { return !(a == b); }
#define HEAP_ZERO_MEMORY 0x00000008
inline HANDLE GetProcessHeap() { return reinterpret_cast<HANDLE>(1); }
inline LPVOID HeapAlloc(HANDLE, DWORD flags, SIZE_T bytes) { return (flags & HEAP_ZERO_MEMORY) ? std::calloc(1, bytes) : std::malloc(bytes); }
inline BOOL HeapFree(HANDLE, DWORD, LPVOID memory) { std::free(memory); return TRUE; }
#define __analysis_assume(expression)
/* The ray tracing state object helpers, which no sample here uses, assume Windows' wchar_t. */
#define D3DX12_NO_STATE_OBJECT_HELPERS
#include <directx/d3dx12.h>
#include "d3dcompiler.h"

/* Win32 beyond the D3D11 samples'. */
#define WINVER _WIN32_WINNT_WIN10
/* MSVC's _declspec spelling; the gate builds D3D12 samples with -fdeclspec, which keeps
 * __declspec(align(n)) (a constant buffer's size) and ignores dllexport (the Agility SDK's
 * version, which nothing reads here). */
#define _declspec __declspec
typedef unsigned char byte;
typedef void *HLOCAL;
inline HLOCAL LocalFree(HLOCAL) { return nullptr; }
/* The program's path, as GetAssetsPath reads it: the directory it runs in (the gate's run
 * directory, which holds the sample's assets) and a name. */
inline DWORD GetModuleFileNameW(HMODULE, wchar_t *path, DWORD size) {
    static const wchar_t name[] = L".\\tezhip-sample.exe";
    DWORD length = (DWORD)(sizeof(name) / sizeof(name[0]) - 1);
    if (!path || size <= length) return size;
    std::wmemcpy(path, name, length + 1);
    return length;
}
#define GetModuleFileName GetModuleFileNameW
inline wchar_t *GetCommandLineW() {
    static wchar_t line[] = L"tezhip-sample.exe";
    return line;
}
/* The secure CRT's formatting into arrays. Wide formats follow the C library (%ls for a wide
 * string), which the samples' release builds do not reach with one. */
inline int sprintf_s(char *buffer, size_t size, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int written = std::vsnprintf(buffer, size, format, arguments);
    va_end(arguments);
    return written;
}
template <size_t N> inline int sprintf_s(char (&buffer)[N], const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int written = std::vsnprintf(buffer, N, format, arguments);
    va_end(arguments);
    return written;
}
inline int swprintf_s(wchar_t *buffer, size_t size, const wchar_t *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int written = std::vswprintf(buffer, size, format, arguments);
    va_end(arguments);
    return written;
}
template <size_t N> inline int swprintf_s(wchar_t (&buffer)[N], const wchar_t *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int written = std::vswprintf(buffer, N, format, arguments);
    va_end(arguments);
    return written;
}
inline int _wcsnicmp(const wchar_t *a, const wchar_t *b, size_t count) { return wcsncasecmp(a, b, count); }

/* MSVC's library extensions the samples use: std::exception with a message, and std::ifstream of a
 * wide path. */
#include <exception>
#include <fstream>
namespace std {
struct tezhip_samples_exception : exception {
    const char *message;
    tezhip_samples_exception(const char *text = "exception") : message(text) {}
    const char *what() const noexcept override { return message; }
};
struct tezhip_samples_ifstream : basic_ifstream<char> {
    using basic_ifstream<char>::basic_ifstream;
    tezhip_samples_ifstream(const wchar_t *path, ios_base::openmode mode = ios_base::in)
        : basic_ifstream<char>(tezhip_samples_path(path), mode) {}
};
}  // namespace std
#define exception(...) tezhip_samples_exception(__VA_ARGS__)
#define ifstream tezhip_samples_ifstream

/* DirectXMath before the macros below (it names variables L, and calls min and max). */
#include <DirectXMath.h>
/* windows.h's min and max (no NOMINMAX); the C++ library's headers set them aside. */
#ifndef min
#define min(a, b) (((a) < (b)) ? (a) : (b))
#endif
#ifndef max
#define max(a, b) (((a) > (b)) ? (a) : (b))
#endif
/* NAME_D3D12_OBJECT(x) names objects with L#x, which only MSVC makes one wide literal: elsewhere it
 * is L then a narrow literal, and L names nothing here. Release builds name nothing (SetName is
 * empty), so names in narrow strings are taken and dropped. */
#define L
inline void SetName(ID3D12Object *, const char *) {}
inline void SetNameIndexed(ID3D12Object *, const char *, UINT) {}

/* From here on, the samples' own code: wide strings are the C library's. */
#define WCHAR wchar_t
#define PWSTR wchar_t *
#define LPWSTR wchar_t *
#define PCWSTR const wchar_t *
#define LPCWSTR const wchar_t *
#endif
