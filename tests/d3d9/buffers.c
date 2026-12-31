// Tezhip's Direct3D 9 buffers and vertex declarations: vertex and index buffers in each
// pool, their descriptions and locks (nested, partial, DISCARD and NOOVERWRITE keeping what they promise);
// stream sources, indices and declarations bound without program references; vertex declarations validated as
// the runtime validates them; and SetFVF's declarations as Direct3D 9 converts FVFs.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

static ULONG refs(IUnknown *object) { object->lpVtbl->AddRef(object); return object->lpVtbl->Release(object); }

// The declaration SetFVF makes for `fvf` holds `count` elements equal to `expected` (D3DDECL_END after them).
static int check_fvf(IDirect3DDevice9 *device, DWORD fvf, const D3DVERTEXELEMENT9 *expected, UINT count) {
    EXPECT(device->lpVtbl->SetFVF(device, fvf) == D3D_OK);
    DWORD got = 0;
    EXPECT(device->lpVtbl->GetFVF(device, &got) == D3D_OK && got == fvf);
    IDirect3DVertexDeclaration9 *declaration = NULL;
    EXPECT(device->lpVtbl->GetVertexDeclaration(device, &declaration) == D3D_OK && declaration != NULL);
    D3DVERTEXELEMENT9 elements[MAXD3DDECLLENGTH + 1];
    UINT n = 0;
    EXPECT(declaration->lpVtbl->GetDeclaration(declaration, NULL, &n) == D3D_OK && n == count + 1);
    EXPECT(declaration->lpVtbl->GetDeclaration(declaration, elements, &n) == D3D_OK && n == count + 1);
    for (UINT k = 0; k < count; k++) {
        if (memcmp(&elements[k], &expected[k], sizeof elements[k])) {
            fprintf(stderr, "fvf %#lx element %u: stream %u offset %u type %u method %u usage %u index %u\n", (unsigned long)fvf, k,
                elements[k].Stream, elements[k].Offset, elements[k].Type, elements[k].Method, elements[k].Usage, elements[k].UsageIndex);
            return 1;
        }
    }
    EXPECT(elements[count].Stream == 0xff && elements[count].Type == D3DDECLTYPE_UNUSED);
    declaration->lpVtbl->Release(declaration);
    return 0;
}

int main(void) {
    void *layer = layer_metal(8, 8);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS parameters;
    memset(&parameters, 0, sizeof parameters);
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    IDirect3DDevice9 *device = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &device) == D3D_OK);

    // Vertex buffers: descriptions, zeroed contents, nested and partial locks.
    IDirect3DVertexBuffer9 *vb = NULL;
    EXPECT(device->lpVtbl->CreateVertexBuffer(device, 64, D3DUSAGE_WRITEONLY | D3DUSAGE_DYNAMIC, D3DFVF_XYZ, D3DPOOL_DEFAULT, &vb, NULL) == D3D_OK);
    EXPECT(refs((IUnknown *)device) == 2);
    D3DVERTEXBUFFER_DESC vdesc;
    EXPECT(vb->lpVtbl->GetDesc(vb, &vdesc) == D3D_OK && vdesc.Size == 64 && vdesc.FVF == D3DFVF_XYZ && vdesc.Format == D3DFMT_VERTEXDATA &&
        vdesc.Type == D3DRTYPE_VERTEXBUFFER && vdesc.Pool == D3DPOOL_DEFAULT);
    uint8_t *data = NULL, *inner = NULL;
    EXPECT(vb->lpVtbl->Lock(vb, 0, 0, (void **)&data, 0) == D3D_OK && data != NULL);
    for (int i = 0; i < 64; i++) EXPECT(data[i] == 0);
    EXPECT(vb->lpVtbl->Lock(vb, 16, 8, (void **)&inner, D3DLOCK_NOOVERWRITE) == D3D_OK && inner == data + 16);
    memset(data, 0x5a, 64);
    EXPECT(vb->lpVtbl->Unlock(vb) == D3D_OK);
    EXPECT(vb->lpVtbl->Unlock(vb) == D3D_OK);
    EXPECT(vb->lpVtbl->Unlock(vb) == D3DERR_INVALIDCALL);
    EXPECT(vb->lpVtbl->Lock(vb, 60, 8, (void **)&data, 0) == D3DERR_INVALIDCALL);
    EXPECT(vb->lpVtbl->Lock(vb, 0, 0, (void **)&data, D3DLOCK_NOOVERWRITE) == D3D_OK && data[63] == 0x5a);
    EXPECT(vb->lpVtbl->Unlock(vb) == D3D_OK);
    EXPECT(vb->lpVtbl->Lock(vb, 0, 0, (void **)&data, D3DLOCK_DISCARD) == D3D_OK && data != NULL);
    EXPECT(vb->lpVtbl->Unlock(vb) == D3D_OK);
    // Index buffers take INDEX16 and INDEX32 alone; MANAGED buffers lock as any.
    IDirect3DIndexBuffer9 *ib = NULL;
    EXPECT(device->lpVtbl->CreateIndexBuffer(device, 12, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &ib, NULL) == D3DERR_INVALIDCALL && ib == NULL);
    EXPECT(device->lpVtbl->CreateIndexBuffer(device, 12, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib, NULL) == D3D_OK);
    // Buffers are not made in the SCRATCH pool.
    {
        IDirect3DVertexBuffer9 *scratch_vb = (IDirect3DVertexBuffer9 *)1;
        IDirect3DIndexBuffer9 *scratch_ib = (IDirect3DIndexBuffer9 *)1;
        EXPECT(device->lpVtbl->CreateVertexBuffer(device, 64, 0, 0, D3DPOOL_SCRATCH, &scratch_vb, NULL) == D3DERR_INVALIDCALL && scratch_vb == NULL);
        EXPECT(device->lpVtbl->CreateIndexBuffer(device, 12, 0, D3DFMT_INDEX16, D3DPOOL_SCRATCH, &scratch_ib, NULL) == D3DERR_INVALIDCALL && scratch_ib == NULL);
    }
    D3DINDEXBUFFER_DESC idesc;
    EXPECT(ib->lpVtbl->GetDesc(ib, &idesc) == D3D_OK && idesc.Format == D3DFMT_INDEX16 && idesc.Size == 12 && idesc.Type == D3DRTYPE_INDEXBUFFER);
    uint16_t *indices = NULL;
    EXPECT(ib->lpVtbl->Lock(ib, 0, 0, (void **)&indices, 0) == D3D_OK);
    for (int i = 0; i < 6; i++) indices[i] = (uint16_t)i;
    EXPECT(ib->lpVtbl->Unlock(ib) == D3D_OK);
    void *face = NULL;
    EXPECT(ib->lpVtbl->QueryInterface(ib, &IID_IDirect3DVertexBuffer9, &face) == E_NOINTERFACE);
    EXPECT(ib->lpVtbl->QueryInterface(ib, &IID_IDirect3DResource9, &face) == D3D_OK && face == ib);
    EXPECT(ib->lpVtbl->Release(ib) == 1);
    // A vertex buffer is not an index buffer.
    EXPECT(device->lpVtbl->SetIndices(device, (IDirect3DIndexBuffer9 *)vb) == D3DERR_INVALIDCALL);

    // Bindings take no program references; getters give one.
    EXPECT(device->lpVtbl->SetStreamSource(device, 0, vb, 2, 12) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->SetStreamSource(device, 16, vb, 0, 12) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->SetStreamSource(device, 1, vb, 4, 12) == D3D_OK);
    EXPECT(refs((IUnknown *)vb) == 1);
    EXPECT(device->lpVtbl->SetIndices(device, ib) == D3D_OK);
    IDirect3DVertexBuffer9 *got = NULL;
    UINT offset = 0, stride = 0;
    EXPECT(device->lpVtbl->GetStreamSource(device, 1, &got, &offset, &stride) == D3D_OK && got == vb && offset == 4 && stride == 12);
    EXPECT(refs((IUnknown *)vb) == 2);
    got->lpVtbl->Release(got);
    EXPECT(device->lpVtbl->SetStreamSourceFreq(device, 0, D3DSTREAMSOURCE_INSTANCEDATA | 1) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->SetStreamSourceFreq(device, 1, D3DSTREAMSOURCE_INSTANCEDATA | 1) == D3D_OK);
    UINT setting = 0;
    EXPECT(device->lpVtbl->GetStreamSourceFreq(device, 1, &setting) == D3D_OK && setting == (D3DSTREAMSOURCE_INSTANCEDATA | 1));
    // A count of 0 is taken with a flag, not without one or with both.
    EXPECT(device->lpVtbl->SetStreamSourceFreq(device, 2, 0) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->SetStreamSourceFreq(device, 2, D3DSTREAMSOURCE_INDEXEDDATA) == D3D_OK);
    EXPECT(device->lpVtbl->SetStreamSourceFreq(device, 2, D3DSTREAMSOURCE_INSTANCEDATA) == D3D_OK);
    EXPECT(device->lpVtbl->SetStreamSourceFreq(device, 2, D3DSTREAMSOURCE_INSTANCEDATA | D3DSTREAMSOURCE_INDEXEDDATA) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->GetStreamSourceFreq(device, 2, &setting) == D3D_OK && setting == D3DSTREAMSOURCE_INSTANCEDATA);
    EXPECT(device->lpVtbl->SetStreamSourceFreq(device, 2, 1) == D3D_OK);
    // A bound buffer released by the program stays bound, holding no device reference.
    EXPECT(vb->lpVtbl->Release(vb) == 0);
    EXPECT(ib->lpVtbl->Release(ib) == 0);
    EXPECT(refs((IUnknown *)device) == 1);
    EXPECT(device->lpVtbl->GetStreamSource(device, 1, &got, &offset, &stride) == D3D_OK && got == vb);
    got->lpVtbl->Release(got);
    EXPECT(device->lpVtbl->SetStreamSource(device, 1, NULL, 0, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetIndices(device, NULL) == D3D_OK);

    // Vertex declarations.
    static const D3DVERTEXELEMENT9 good[] = { { 0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0 },
        { 1, 0, D3DDECLTYPE_D3DCOLOR, 0, D3DDECLUSAGE_COLOR, 0 }, D3DDECL_END() };
    static const D3DVERTEXELEMENT9 twice[] = { { 0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0 },
        { 0, 12, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0 }, D3DDECL_END() };
    static const D3DVERTEXELEMENT9 unaligned[] = { { 0, 1, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0 }, D3DDECL_END() };
    IDirect3DVertexDeclaration9 *declaration = NULL;
    EXPECT(device->lpVtbl->CreateVertexDeclaration(device, twice, &declaration) == D3DERR_INVALIDCALL && declaration == NULL);
    EXPECT(device->lpVtbl->CreateVertexDeclaration(device, unaligned, &declaration) == E_FAIL);
    // GetFVF answers the FVF a made declaration is exactly (with a position), else 0; SetFVF's XYZB5 and XYZB2 with
    // LASTBETA_D3DCOLOR convert as Windows converts them.
    {
        static const D3DVERTEXELEMENT9 plain_xyz[] = {{0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0}, D3DDECL_END()};
        static const D3DVERTEXELEMENT9 lit[] = {{0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0},
            {0, 12, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_NORMAL, 0}, {0, 24, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0}, D3DDECL_END()};
        static const D3DVERTEXELEMENT9 no_position[] = {{0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_NORMAL, 0}, D3DDECL_END()};
        IDirect3DVertexDeclaration9 *made = NULL, *got = NULL;
        DWORD fvf = 1;
        EXPECT(device->lpVtbl->CreateVertexDeclaration(device, plain_xyz, &made) == D3D_OK);
        EXPECT(device->lpVtbl->SetVertexDeclaration(device, made) == D3D_OK);
        EXPECT(device->lpVtbl->GetFVF(device, &fvf) == D3D_OK && fvf == D3DFVF_XYZ);
        made->lpVtbl->Release(made);
        EXPECT(device->lpVtbl->CreateVertexDeclaration(device, lit, &made) == D3D_OK);
        EXPECT(device->lpVtbl->SetVertexDeclaration(device, made) == D3D_OK);
        EXPECT(device->lpVtbl->GetFVF(device, &fvf) == D3D_OK && fvf == (D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1));
        made->lpVtbl->Release(made);
        EXPECT(device->lpVtbl->CreateVertexDeclaration(device, no_position, &made) == D3D_OK);
        EXPECT(device->lpVtbl->SetVertexDeclaration(device, made) == D3D_OK);
        EXPECT(device->lpVtbl->GetFVF(device, &fvf) == D3D_OK && fvf == 0);
        made->lpVtbl->Release(made);
        D3DVERTEXELEMENT9 elements[MAXD3DDECLLENGTH + 1];
        UINT count = 0;
        EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZB5) == D3D_OK);
        EXPECT(device->lpVtbl->GetVertexDeclaration(device, &got) == D3D_OK);
        EXPECT(got->lpVtbl->GetDeclaration(got, elements, &count) == D3D_OK && count == 4);
        EXPECT(elements[1].Type == D3DDECLTYPE_FLOAT4 && elements[2].Type == D3DDECLTYPE_FLOAT1 && elements[2].Offset == 28 &&
            elements[2].Usage == D3DDECLUSAGE_BLENDINDICES);
        got->lpVtbl->Release(got);
        EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZB2 | D3DFVF_LASTBETA_D3DCOLOR) == D3D_OK);
        EXPECT(device->lpVtbl->GetVertexDeclaration(device, &got) == D3D_OK);
        EXPECT(got->lpVtbl->GetDeclaration(got, elements, &count) == D3D_OK && count == 4);
        EXPECT(elements[1].Type == D3DDECLTYPE_D3DCOLOR && elements[2].Type == D3DDECLTYPE_UBYTE4 && elements[2].Offset == 16);
        // SetFVF(0) leaves the bound declaration.
        EXPECT(device->lpVtbl->SetFVF(device, 0) == D3D_OK);
        IDirect3DVertexDeclaration9 *kept = NULL;
        EXPECT(device->lpVtbl->GetVertexDeclaration(device, &kept) == D3D_OK && kept == got);
        if (kept) kept->lpVtbl->Release(kept);
        got->lpVtbl->Release(got);
        EXPECT(device->lpVtbl->SetVertexDeclaration(device, NULL) == D3D_OK);
    }
    // So does an UNUSED element before the end.
    {
        const D3DVERTEXELEMENT9 unused[] = {{0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0},
            {0, 16, D3DDECLTYPE_UNUSED, 0, D3DDECLUSAGE_TEXCOORD, 0}, D3DDECL_END()};
        EXPECT(device->lpVtbl->CreateVertexDeclaration(device, unused, &declaration) == E_FAIL);
    }
    EXPECT(device->lpVtbl->CreateVertexDeclaration(device, good, &declaration) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexDeclaration(device, declaration) == D3D_OK);
    DWORD fvf = 1;
    EXPECT(device->lpVtbl->GetFVF(device, &fvf) == D3D_OK && fvf == 0);
    EXPECT(refs((IUnknown *)declaration) == 1);
    declaration->lpVtbl->Release(declaration);

    // FVFs as Direct3D 9 converts them.
    const D3DVERTEXELEMENT9 tile[] = { { 0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0 },
        { 0, 12, D3DDECLTYPE_D3DCOLOR, 0, D3DDECLUSAGE_COLOR, 0 }, { 0, 16, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0 } };
    if (check_fvf(device, D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1, tile, 3)) return 1;
    const D3DVERTEXELEMENT9 blended[] = { { 0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0 },
        { 0, 12, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_BLENDWEIGHT, 0 }, { 0, 20, D3DDECLTYPE_UBYTE4, 0, D3DDECLUSAGE_BLENDINDICES, 0 },
        { 0, 24, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_NORMAL, 0 } };
    if (check_fvf(device, D3DFVF_XYZB3 | D3DFVF_LASTBETA_UBYTE4 | D3DFVF_NORMAL, blended, 4)) return 1;
    const D3DVERTEXELEMENT9 transformed[] = { { 0, 0, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_POSITIONT, 0 },
        { 0, 16, D3DDECLTYPE_FLOAT1, 0, D3DDECLUSAGE_PSIZE, 0 }, { 0, 20, D3DDECLTYPE_D3DCOLOR, 0, D3DDECLUSAGE_COLOR, 1 },
        { 0, 24, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0 }, { 0, 32, D3DDECLTYPE_FLOAT1, 0, D3DDECLUSAGE_TEXCOORD, 1 },
        { 0, 36, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TEXCOORD, 2 } };
    if (check_fvf(device, D3DFVF_XYZRHW | D3DFVF_PSIZE | D3DFVF_SPECULAR | D3DFVF_TEX3 | D3DFVF_TEXCOORDSIZE1(1) | D3DFVF_TEXCOORDSIZE4(2),
        transformed, 6)) return 1;
    // A cached FVF's declaration is the same object again.
    IDirect3DVertexDeclaration9 *first = NULL, *again = NULL;
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1) == D3D_OK);
    EXPECT(device->lpVtbl->GetVertexDeclaration(device, &first) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZ) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1) == D3D_OK);
    EXPECT(device->lpVtbl->GetVertexDeclaration(device, &again) == D3D_OK && again == first);
    first->lpVtbl->Release(first);
    again->lpVtbl->Release(again);

    EXPECT(refs((IUnknown *)device) == 1);
    EXPECT(device->lpVtbl->Release(device) == 0);
    EXPECT(d3d->lpVtbl->Release(d3d) == 0);
    EXPECT(tezhip_d3d9_window_release(window) == S_OK);
    layer_release(layer);
    printf("d3d9 buffers: ok\n");
    return 0;
}
