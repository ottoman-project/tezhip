/* Tezhip's external test suites: Windows SDK declarations third-party D3D11 tests name that Tezhip's
 * header leaves out, at Microsoft's layouts (d3dcommon.h: the blob, shader macros and includes). */
#ifndef TEZHIP_SUITES_D3D_H
#define TEZHIP_SUITES_D3D_H

/* X3's D3D12 cases (TEZHIP_SUITES_D3D12) take these from Microsoft's d3dcommon.h and d3d12.h. */
#ifndef TEZHIP_SUITES_D3D12
/* Tezhip's <tezhip/d3d10.h> gives the blob, macro and include types itself (X12 to X14). */
#ifndef TEZHIP_D3DCOMMON_SHADER_TYPES
typedef struct _D3D_SHADER_MACRO { const char *Name; const char *Definition; } D3D_SHADER_MACRO;
typedef D3D_SHADER_MACRO *LPD3D_SHADER_MACRO;

typedef struct ID3D10Blob ID3D10Blob;
typedef struct ID3D10BlobVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ID3D10Blob *This, REFIID riid, void **ppvObject);
    ULONG (STDMETHODCALLTYPE *AddRef)(ID3D10Blob *This);
    ULONG (STDMETHODCALLTYPE *Release)(ID3D10Blob *This);
    void *(STDMETHODCALLTYPE *GetBufferPointer)(ID3D10Blob *This);
    SIZE_T (STDMETHODCALLTYPE *GetBufferSize)(ID3D10Blob *This);
} ID3D10BlobVtbl;
struct ID3D10Blob { const ID3D10BlobVtbl *lpVtbl; };
typedef ID3D10Blob ID3DBlob;
typedef ID3D10Blob *LPD3D10BLOB;
typedef ID3D10Blob *LPD3DBLOB;
TEZHIP_SUITES_IID(ID3D10Blob, 0x8ba5fb08, 0x5195, 0x40e2, 0xac, 0x58, 0x0d, 0x98, 0x9c, 0x3a, 0x01, 0x02)
#define IID_ID3DBlob IID_ID3D10Blob
#define ID3D10Blob_QueryInterface(This, riid, ppvObject) ((This)->lpVtbl->QueryInterface((This), riid, ppvObject))
#define ID3D10Blob_AddRef(This) ((This)->lpVtbl->AddRef((This)))
#define ID3D10Blob_Release(This) ((This)->lpVtbl->Release((This)))
#define ID3D10Blob_GetBufferPointer(This) ((This)->lpVtbl->GetBufferPointer((This)))
#define ID3D10Blob_GetBufferSize(This) ((This)->lpVtbl->GetBufferSize((This)))
#define ID3DBlob_QueryInterface ID3D10Blob_QueryInterface
#define ID3DBlob_AddRef ID3D10Blob_AddRef
#define ID3DBlob_Release ID3D10Blob_Release
#define ID3DBlob_GetBufferPointer ID3D10Blob_GetBufferPointer
#define ID3DBlob_GetBufferSize ID3D10Blob_GetBufferSize

typedef enum _D3D_INCLUDE_TYPE { D3D_INCLUDE_LOCAL = 0, D3D_INCLUDE_SYSTEM = 1, D3D_INCLUDE_FORCE_DWORD = 0x7fffffff } D3D_INCLUDE_TYPE;
typedef struct ID3DInclude ID3DInclude;
typedef struct ID3DIncludeVtbl {
    HRESULT (STDMETHODCALLTYPE *Open)(ID3DInclude *This, D3D_INCLUDE_TYPE include_type, const char *filename, const void *parent_data,
        const void **data, UINT *size);
    HRESULT (STDMETHODCALLTYPE *Close)(ID3DInclude *This, const void *data);
} ID3DIncludeVtbl;
struct ID3DInclude { const ID3DIncludeVtbl *lpVtbl; };
typedef ID3DInclude *LPD3DINCLUDE;
#define ID3DInclude_Open(This, include_type, filename, parent_data, data, size) ((This)->lpVtbl->Open((This), include_type, filename, parent_data, data, size))
#define ID3DInclude_Close(This, data) ((This)->lpVtbl->Close((This), data))
#endif
/* vkd3d's vkd3d_d3d12.h is WIDL output for the Windows SDK, which the D3D11 backend does not need:
 * it uses only the few D3D12 types vkd3d's shared runner header holds (a sampler's filter, address
 * modes and comparison, the stencil faces, readback boxes), passing them to D3D11 as they are.
 * Those are D3D11's at Microsoft's same values and layouts (shader_runner.c, built for Unix, sees
 * vkd3d_d3d12.h's, of the same layouts), so vkd3d_d3d12.h is skipped. */
#define __vkd3d_d3d12_h__
typedef D3D11_FILTER D3D12_FILTER;
typedef D3D11_TEXTURE_ADDRESS_MODE D3D12_TEXTURE_ADDRESS_MODE;
typedef D3D11_COMPARISON_FUNC D3D12_COMPARISON_FUNC;
typedef D3D11_STENCIL_OP D3D12_STENCIL_OP;
typedef D3D11_DEPTH_STENCILOP_DESC D3D12_DEPTH_STENCILOP_DESC;
typedef D3D11_BOX D3D12_BOX;
typedef struct ID3D12Device ID3D12Device;
typedef struct ID3D12VersionedRootSignatureDeserializer ID3D12VersionedRootSignatureDeserializer;
#endif
/* The SDK's other data declarations Tezhip's header leaves out (constants, enumerators, IIDs, plain
 * structures, such as the D3D11.1 to 11.3 feature queries vkd3d's runner makes) are generated from
 * Wine's IDL files into tezhip_suites_sdk.h (tests/suites/tools/idl_data.py). */
#endif
