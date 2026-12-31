/* Tezhip's D3D11 sample gate: <d3dcompiler.h> over vkd3d-utils' D3DCompile (vkd3d 2.1, test tooling
 * only), at Microsoft's layouts: the blob and include interfaces as C++ classes, whose vtables are
 * the C ones vkd3d's objects have. D3DCompileFromFile reads the file and compiles its contents. */
#ifndef TEZHIP_SAMPLES_D3DCOMPILER_H
#define TEZHIP_SAMPLES_D3DCOMPILER_H
#include "d3d11.h"
#include <vector>

/* D3D12 samples have DirectX-Headers' d3dcommon.h, which declares the macro, blob and include
 * types (the blob's IID is given here, which Tezhip's library does not define). */
#ifdef TEZHIP_SAMPLES_D3D12
template <> struct tezhip_uuid<ID3D10Blob> {
    static const IID &value() {
        static const IID iid = { 0x8ba5fb08, 0x5195, 0x40e2, { 0xac, 0x58, 0x0d, 0x98, 0x9c, 0x3a, 0x01, 0x02 } };
        return iid;
    }
};
#else
typedef struct _D3D_SHADER_MACRO { LPCSTR Name; LPCSTR Definition; } D3D_SHADER_MACRO, *LPD3D_SHADER_MACRO;
struct ID3D10Blob : public IUnknown {
    virtual LPVOID STDMETHODCALLTYPE GetBufferPointer() = 0;
    virtual SIZE_T STDMETHODCALLTYPE GetBufferSize() = 0;
};
typedef ID3D10Blob ID3DBlob;
typedef ID3D10Blob *LPD3D10BLOB;
typedef ID3D10Blob *LPD3DBLOB;
static const IID IID_ID3D10Blob = { 0x8ba5fb08, 0x5195, 0x40e2, { 0xac, 0x58, 0x0d, 0x98, 0x9c, 0x3a, 0x01, 0x02 } };
template <> struct tezhip_uuid<ID3D10Blob> { static const IID &value() { return IID_ID3D10Blob; } };

typedef enum _D3D_INCLUDE_TYPE { D3D_INCLUDE_LOCAL = 0, D3D_INCLUDE_SYSTEM = 1 } D3D_INCLUDE_TYPE;
struct ID3DInclude {
    virtual HRESULT STDMETHODCALLTYPE Open(D3D_INCLUDE_TYPE type, LPCSTR name, LPCVOID parent, LPCVOID *data, UINT *size) = 0;
    virtual HRESULT STDMETHODCALLTYPE Close(LPCVOID data) = 0;
};
typedef ID3DInclude *LPD3DINCLUDE;
#endif
#define D3D_COMPILE_STANDARD_FILE_INCLUDE ((ID3DInclude *)(UINT_PTR)1)

#define D3DCOMPILE_DEBUG (1 << 0)
#define D3DCOMPILE_SKIP_VALIDATION (1 << 1)
#define D3DCOMPILE_SKIP_OPTIMIZATION (1 << 2)
#define D3DCOMPILE_PACK_MATRIX_ROW_MAJOR (1 << 3)
#define D3DCOMPILE_PACK_MATRIX_COLUMN_MAJOR (1 << 4)
#define D3DCOMPILE_PARTIAL_PRECISION (1 << 5)
#define D3DCOMPILE_NO_PRESHADER (1 << 8)
#define D3DCOMPILE_AVOID_FLOW_CONTROL (1 << 9)
#define D3DCOMPILE_PREFER_FLOW_CONTROL (1 << 10)
#define D3DCOMPILE_ENABLE_STRICTNESS (1 << 11)
#define D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY (1 << 12)
#define D3DCOMPILE_IEEE_STRICTNESS (1 << 13)
#define D3DCOMPILE_OPTIMIZATION_LEVEL0 (1 << 14)
#define D3DCOMPILE_OPTIMIZATION_LEVEL1 0
#define D3DCOMPILE_OPTIMIZATION_LEVEL2 ((1 << 14) | (1 << 15))
#define D3DCOMPILE_OPTIMIZATION_LEVEL3 (1 << 15)
#define D3DCOMPILE_WARNINGS_ARE_ERRORS (1 << 18)

extern "C" HRESULT D3DCompile(LPCVOID data, SIZE_T size, LPCSTR name, const D3D_SHADER_MACRO *macros, ID3DInclude *include,
    LPCSTR entry, LPCSTR target, UINT flags, UINT effect_flags, ID3DBlob **code, ID3DBlob **errors);
extern "C" HRESULT D3DCreateBlob(SIZE_T size, ID3DBlob **blob);

/* Includes read from files relative to the working directory, as the standard handler's are
 * relative to the including file's (the samples' shaders sit in one directory). */
struct TezhipSamplesFileInclude : public ID3DInclude {
    HRESULT STDMETHODCALLTYPE Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID *data, UINT *size) override {
        HANDLE file = tezhip_samples_open(name);
        LARGE_INTEGER length;
        if (!file) return E_FAIL;
        if (!tezhip_samples_size(file, &length)) { tezhip_samples_close(file); return E_FAIL; }
        char *bytes = new char[(size_t)length.QuadPart + 1];
        DWORD read = 0;
        BOOL ok = tezhip_samples_read(file, bytes, (DWORD)length.QuadPart, &read);
        tezhip_samples_close(file);
        if (!ok) { delete[] bytes; return E_FAIL; }
        *data = bytes;
        *size = read;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Close(LPCVOID data) override { delete[] (const char *)data; return S_OK; }
};

inline HRESULT D3DCompileFromFile(const wchar_t *file_name, const D3D_SHADER_MACRO *macros, ID3DInclude *include, LPCSTR entry, LPCSTR target,
    UINT flags, UINT effect_flags, ID3DBlob **code, ID3DBlob **errors) {
    std::string path = tezhip_samples_path(file_name);
    HANDLE file = tezhip_samples_open(path.c_str());
    LARGE_INTEGER length;
    if (!file) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    if (!tezhip_samples_size(file, &length)) { tezhip_samples_close(file); return E_FAIL; }
    std::vector<char> bytes((size_t)length.QuadPart);
    DWORD read = 0;
    BOOL ok = tezhip_samples_read(file, bytes.data(), (DWORD)bytes.size(), &read);
    tezhip_samples_close(file);
    if (!ok) return E_FAIL;
    TezhipSamplesFileInclude files;
    if (include == D3D_COMPILE_STANDARD_FILE_INCLUDE) include = &files;
    return D3DCompile(bytes.data(), read, path.c_str(), macros, include, entry, target, flags, effect_flags, code, errors);
}
#endif
