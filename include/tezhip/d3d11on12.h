#ifndef TEZHIP_D3D11ON12_H
#define TEZHIP_D3D11ON12_H
/* Direct3D 11 on 12: D3D11On12CreateDevice, D3D11_RESOURCE_FLAGS and ID3D11On12Device to 2, as
 * Microsoft's d3d11on12.h declares them (tests/suites/check_header.py compares). The D3D12 types they name
 * (ID3D12CommandQueue, ID3D12Fence, D3D12_RESOURCE_STATES) are opaque here unless the DirectX-Headers d3d12.h, which
 * <tezhip/d3d12.h> includes, came first. */
#include "d3d11.h"
#ifdef __cplusplus
extern "C" {
#endif

#ifndef __d3d12_h__
#if defined(__cplusplus) && !defined(CINTERFACE)
struct ID3D12CommandQueue;
struct ID3D12Fence;
#else
typedef struct ID3D12CommandQueue ID3D12CommandQueue;
typedef struct ID3D12Fence ID3D12Fence;
#endif
typedef UINT D3D12_RESOURCE_STATES;
#endif

#if defined(__cplusplus) && !defined(CINTERFACE)
#define TEZHIP_D11_INTERFACE(name, base) struct name;
#else
#define TEZHIP_D11_INTERFACE(name, base) typedef struct name name; struct name { const struct name##Vtbl *lpVtbl; };
#endif
#define TEZHIP_D11_IID(name, d1, d2, d3, b0, b1, b2, b3, b4, b5, b6, b7) \
    static const IID IID_##name __attribute__((unused)) = { d1, d2, d3, { b0, b1, b2, b3, b4, b5, b6, b7 } };

typedef struct D3D11_RESOURCE_FLAGS {
    UINT BindFlags;
    UINT MiscFlags;
    UINT CPUAccessFlags;
    UINT StructureByteStride;
} D3D11_RESOURCE_FLAGS;

TEZHIP_D11_INTERFACE(ID3D11On12Device, IUnknown)
TEZHIP_D11_IID(ID3D11On12Device, 0x85611e73, 0x70a9, 0x490e, 0x96, 0x14, 0xa9, 0xe3, 0x02, 0x77, 0x79, 0x04)
TEZHIP_D11_INTERFACE(ID3D11On12Device1, ID3D11On12Device)
TEZHIP_D11_IID(ID3D11On12Device1, 0xbdb64df4, 0xea2f, 0x4c70, 0xb8, 0x61, 0xaa, 0xab, 0x12, 0x58, 0xbb, 0x5d)
TEZHIP_D11_INTERFACE(ID3D11On12Device2, ID3D11On12Device1)
TEZHIP_D11_IID(ID3D11On12Device2, 0xdc90f331, 0x4740, 0x43fa, 0x86, 0x6e, 0x67, 0xf1, 0x2c, 0xb5, 0x82, 0x23)

typedef struct ID3D11On12DeviceVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID3D11On12Device *This, REFIID riid, void **ppvObject);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID3D11On12Device *This);
    ULONG (STDMETHODCALLTYPE *Release)(ID3D11On12Device *This);
    HRESULT (STDMETHODCALLTYPE *CreateWrappedResource)(ID3D11On12Device *This, IUnknown *pResource12, const D3D11_RESOURCE_FLAGS *pFlags11,
        D3D12_RESOURCE_STATES InState, D3D12_RESOURCE_STATES OutState, REFIID riid, void **ppResource11);
    void (STDMETHODCALLTYPE *ReleaseWrappedResources)(ID3D11On12Device *This, ID3D11Resource *const *ppResources, UINT NumResources);
    void (STDMETHODCALLTYPE *AcquireWrappedResources)(ID3D11On12Device *This, ID3D11Resource *const *ppResources, UINT NumResources);
} ID3D11On12DeviceVtbl;

typedef struct ID3D11On12Device1Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID3D11On12Device1 *This, REFIID riid, void **ppvObject);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID3D11On12Device1 *This);
    ULONG (STDMETHODCALLTYPE *Release)(ID3D11On12Device1 *This);
    HRESULT (STDMETHODCALLTYPE *CreateWrappedResource)(ID3D11On12Device1 *This, IUnknown *pResource12, const D3D11_RESOURCE_FLAGS *pFlags11,
        D3D12_RESOURCE_STATES InState, D3D12_RESOURCE_STATES OutState, REFIID riid, void **ppResource11);
    void (STDMETHODCALLTYPE *ReleaseWrappedResources)(ID3D11On12Device1 *This, ID3D11Resource *const *ppResources, UINT NumResources);
    void (STDMETHODCALLTYPE *AcquireWrappedResources)(ID3D11On12Device1 *This, ID3D11Resource *const *ppResources, UINT NumResources);
    HRESULT (STDMETHODCALLTYPE *GetD3D12Device)(ID3D11On12Device1 *This, REFIID riid, void **ppvDevice);
} ID3D11On12Device1Vtbl;

typedef struct ID3D11On12Device2Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID3D11On12Device2 *This, REFIID riid, void **ppvObject);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID3D11On12Device2 *This);
    ULONG (STDMETHODCALLTYPE *Release)(ID3D11On12Device2 *This);
    HRESULT (STDMETHODCALLTYPE *CreateWrappedResource)(ID3D11On12Device2 *This, IUnknown *pResource12, const D3D11_RESOURCE_FLAGS *pFlags11,
        D3D12_RESOURCE_STATES InState, D3D12_RESOURCE_STATES OutState, REFIID riid, void **ppResource11);
    void (STDMETHODCALLTYPE *ReleaseWrappedResources)(ID3D11On12Device2 *This, ID3D11Resource *const *ppResources, UINT NumResources);
    void (STDMETHODCALLTYPE *AcquireWrappedResources)(ID3D11On12Device2 *This, ID3D11Resource *const *ppResources, UINT NumResources);
    HRESULT (STDMETHODCALLTYPE *GetD3D12Device)(ID3D11On12Device2 *This, REFIID riid, void **ppvDevice);
    HRESULT (STDMETHODCALLTYPE *UnwrapUnderlyingResource)(ID3D11On12Device2 *This, ID3D11Resource *pResource11, ID3D12CommandQueue *pCommandQueue,
        REFIID riid, void **ppvResource12);
    HRESULT (STDMETHODCALLTYPE *ReturnUnderlyingResource)(ID3D11On12Device2 *This, ID3D11Resource *pResource11, UINT NumSync,
        UINT64 *pSignalValues, ID3D12Fence **ppFences);
} ID3D11On12Device2Vtbl;

HRESULT TEZHIP_WINAPI D3D11On12CreateDevice(IUnknown *pDevice, UINT Flags, const D3D_FEATURE_LEVEL *pFeatureLevels, UINT FeatureLevels,
    IUnknown *const *ppCommandQueues, UINT NumQueues, UINT NodeMask, ID3D11Device **ppDevice, ID3D11DeviceContext **ppImmediateContext,
    D3D_FEATURE_LEVEL *pChosenFeatureLevel);
#undef TEZHIP_D11_INTERFACE
#undef TEZHIP_D11_IID
#ifdef __cplusplus
}
#endif
/* BEGIN C++ interfaces: generated by tools/com_cxx.py from the vtables above; do not edit. */
#if defined(__cplusplus) && !defined(CINTERFACE)
struct ID3D11On12Device : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateWrappedResource(IUnknown *pResource12, const D3D11_RESOURCE_FLAGS *pFlags11, D3D12_RESOURCE_STATES InState, D3D12_RESOURCE_STATES OutState, REFIID riid, void **ppResource11) = 0;
    virtual void STDMETHODCALLTYPE ReleaseWrappedResources(ID3D11Resource *const *ppResources, UINT NumResources) = 0;
    virtual void STDMETHODCALLTYPE AcquireWrappedResources(ID3D11Resource *const *ppResources, UINT NumResources) = 0;
};
struct ID3D11On12Device1 : public ID3D11On12Device {
    virtual HRESULT STDMETHODCALLTYPE GetD3D12Device(REFIID riid, void **ppvDevice) = 0;
};
struct ID3D11On12Device2 : public ID3D11On12Device1 {
    virtual HRESULT STDMETHODCALLTYPE UnwrapUnderlyingResource(ID3D11Resource *pResource11, ID3D12CommandQueue *pCommandQueue, REFIID riid, void **ppvResource12) = 0;
    virtual HRESULT STDMETHODCALLTYPE ReturnUnderlyingResource(ID3D11Resource *pResource11, UINT NumSync, UINT64 *pSignalValues, ID3D12Fence **ppFences) = 0;
};
template <> struct tezhip_uuid<ID3D11On12Device> { static const IID &value() { return IID_ID3D11On12Device; } };
template <> struct tezhip_uuid<ID3D11On12Device1> { static const IID &value() { return IID_ID3D11On12Device1; } };
template <> struct tezhip_uuid<ID3D11On12Device2> { static const IID &value() { return IID_ID3D11On12Device2; } };
#if !defined(_MSC_VER) && !defined(__uuidof)
#define __uuidof(type) (tezhip_uuid<__typeof__(type)>::value())
#endif
#endif
/* END C++ interfaces */
#endif
