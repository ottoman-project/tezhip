/* The Direct3D 10 faces of Direct3D 11's objects (src/d3d11/d3d10_faces.yugo), on a D3D11
 * device at Tezhip's private level:
 * - each object kind Direct3D 10 has answers its Direct3D 10 interface (and their bases), the face answers
 *   the Direct3D 11 interface and IUnknown back as the object's, and both count the same references;
 * - private data set through either is the other's;
 * - descriptions through the face are Direct3D 10's: misc flags renumbered (keyed mutex 0x100 -> 0x10), a
 *   depth-stencil view's without Flags, a blend state's with the first target's equation and per-target
 *   enables (a target that does not blend reports ONE, ZERO, ADD, as through Direct3D 11);
 * - objects Direct3D 10 lacks answer no face: structured buffers, RESOURCE_CLAMP textures, UAVs,
 *   compute shaders, the streams' queries; ID3D10Predicate only on predicates;
 * - GetDevice answers NULL (a device D3D11CreateDevice made is no Direct3D 10 device);
 * - Map and Unmap on a buffer face, a view's GetResource answering the resource's face, and a
 *   pipeline statistics query's 64-byte Direct3D 10 results through the face. */
#include <tezhip/d3d10.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

/* The descriptions the faces write in place of Direct3D 11's (d3d10_faces.yugo) have Direct3D 11's layouts. */
#define SAME_LAYOUT(a, b) _Static_assert(sizeof(a) == sizeof(b), #a " and " #b)
SAME_LAYOUT(D3D10_TEXTURE1D_DESC, D3D11_TEXTURE1D_DESC);
SAME_LAYOUT(D3D10_TEXTURE2D_DESC, D3D11_TEXTURE2D_DESC);
SAME_LAYOUT(D3D10_TEXTURE3D_DESC, D3D11_TEXTURE3D_DESC);
SAME_LAYOUT(D3D10_SHADER_RESOURCE_VIEW_DESC1, D3D11_SHADER_RESOURCE_VIEW_DESC);
SAME_LAYOUT(D3D10_SHADER_RESOURCE_VIEW_DESC, D3D11_SHADER_RESOURCE_VIEW_DESC);
SAME_LAYOUT(D3D10_RENDER_TARGET_VIEW_DESC, D3D11_RENDER_TARGET_VIEW_DESC);
SAME_LAYOUT(D3D10_SAMPLER_DESC, D3D11_SAMPLER_DESC);
SAME_LAYOUT(D3D10_RASTERIZER_DESC, D3D11_RASTERIZER_DESC);
SAME_LAYOUT(D3D10_DEPTH_STENCIL_DESC, D3D11_DEPTH_STENCIL_DESC);
SAME_LAYOUT(D3D10_BLEND_DESC1, D3D11_BLEND_DESC);
SAME_LAYOUT(D3D10_QUERY_DESC, D3D11_QUERY_DESC);
_Static_assert(offsetof(D3D10_TEXTURE2D_DESC, MiscFlags) == offsetof(D3D11_TEXTURE2D_DESC, MiscFlags), "MiscFlags");
_Static_assert(offsetof(D3D10_TEXTURE3D_DESC, MiscFlags) == offsetof(D3D11_TEXTURE3D_DESC, MiscFlags), "MiscFlags");
_Static_assert(offsetof(D3D10_SAMPLER_DESC, MaxLOD) == offsetof(D3D11_SAMPLER_DESC, MaxLOD), "MaxLOD");
_Static_assert(offsetof(D3D10_RASTERIZER_DESC, AntialiasedLineEnable) == offsetof(D3D11_RASTERIZER_DESC, AntialiasedLineEnable), "raster");
_Static_assert(offsetof(D3D10_DEPTH_STENCIL_DESC, BackFace) == offsetof(D3D11_DEPTH_STENCIL_DESC, BackFace), "BackFace");
_Static_assert(offsetof(D3D10_BLEND_DESC1, RenderTarget) == offsetof(D3D11_BLEND_DESC, RenderTarget), "RenderTarget");

static const char *directory = "tests/d3d11";
static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s.dxbc", directory, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *bytes = malloc(*size);
    if (fread(bytes, 1, *size, f) != *size) { free(bytes); bytes = NULL; }
    fclose(f);
    return bytes;
}

/* Polls a query until its result is ready, sleeping between polls, for up to 10 seconds (slow under the
 * validation layer). */
static HRESULT wait_data(ID3D10Asynchronous *query, void *data, UINT size) {
    HRESULT hr;
    for (int tries = 0; (hr = query->lpVtbl->GetData(query, data, size, 0)) == S_FALSE && tries < 100000; ++tries) {
        struct timespec pause = {0, 100000};
        nanosleep(&pause, NULL);
    }
    return hr;
}

static ULONG refs(IUnknown *u) { u->lpVtbl->AddRef(u); return u->lpVtbl->Release(u); }

/* The face for `iid` on a D3D11 object, checked both ways: the face's own QueryInterface gives the D3D11
 * interface `back` and the same IUnknown, AddRef through the face counts on the object, GetDevice is NULL,
 * and private data set through the face reads through the object. NULL when the object has no face. */
static IUnknown *face_of(IUnknown *object, const IID *iid, const IID *back, int *failed) {
    IUnknown *face = NULL;
    if (object->lpVtbl->QueryInterface(object, iid, (void **)&face) != S_OK) return NULL;
    *failed = 1;
    if (!face || (void *)face == (void *)object) return face;
    IUnknown *again = NULL, *unknown = NULL, *face_unknown = NULL;
    if (face->lpVtbl->QueryInterface(face, back, (void **)&again) != S_OK || again != object) return face;
    again->lpVtbl->Release(again);
    if (object->lpVtbl->QueryInterface(object, &IID_IUnknown, (void **)&unknown) != S_OK) return face;
    if (face->lpVtbl->QueryInterface(face, &IID_IUnknown, (void **)&face_unknown) != S_OK || face_unknown != unknown) return face;
    unknown->lpVtbl->Release(unknown);
    face_unknown->lpVtbl->Release(face_unknown);
    ULONG before = refs(object);
    face->lpVtbl->AddRef(face);
    if (refs(object) != before + 1) return face;
    face->lpVtbl->Release(face);
    /* Every Direct3D 10 face is an ID3D10DeviceChild: its slots 3 to 6 are GetDevice and private data. */
    ID3D10DeviceChild *child = (ID3D10DeviceChild *)face;
    ID3D10Device *device = (ID3D10Device *)(uintptr_t)0xdeadbeef;
    child->lpVtbl->GetDevice(child, &device);
    if (device) return face;
    static const GUID key = {0x5a1d0b10, 0x1234, 0x4321, {1, 2, 3, 4, 5, 6, 7, 8}};
    UINT value = 0x10101010, read = 0, size = sizeof(read);
    if (child->lpVtbl->SetPrivateData(child, &key, sizeof(value), &value) != S_OK) return face;
    ID3D11DeviceChild *object11 = (ID3D11DeviceChild *)object;
    if (object11->lpVtbl->GetPrivateData(object11, &key, &size, &read) != S_OK || read != value) return face;
    *failed = 0;
    return face;
}

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *d = NULL;
    ID3D11DeviceContext *ctx = NULL;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    int failed = 0;

    /* The device made by D3D11CreateDevice is no Direct3D 10 device. */
    void *none = NULL;
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_ID3D10Device, &none) == E_NOINTERFACE && !none);

    /* Buffers: a dynamic constant buffer, mapped through its face; a keyed-mutex buffer's flags; a
     * structured buffer has no face, a raw one has (with no misc flags in Direct3D 10's description). */
    D3D11_BUFFER_DESC bd = {.ByteWidth = 64, .Usage = D3D11_USAGE_DYNAMIC, .BindFlags = D3D11_BIND_CONSTANT_BUFFER,
        .CPUAccessFlags = D3D11_CPU_ACCESS_WRITE};
    ID3D11Buffer *buffer = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &buffer) == S_OK);
    ID3D10Buffer *b10 = (ID3D10Buffer *)face_of((IUnknown *)buffer, &IID_ID3D10Buffer, &IID_ID3D11Buffer, &failed);
    EXPECT(b10 && !failed);
    ID3D10Resource *r10 = NULL;
    EXPECT(buffer->lpVtbl->QueryInterface(buffer, &IID_ID3D10Resource, (void **)&r10) == S_OK && (void *)r10 == (void *)b10);
    r10->lpVtbl->Release(r10);
    D3D10_RESOURCE_DIMENSION dimension = 0;
    b10->lpVtbl->GetType(b10, &dimension);
    EXPECT(dimension == D3D10_RESOURCE_DIMENSION_BUFFER);
    D3D10_BUFFER_DESC b10d;
    b10->lpVtbl->GetDesc(b10, &b10d);
    EXPECT(b10d.ByteWidth == 64 && b10d.Usage == D3D10_USAGE_DYNAMIC && b10d.BindFlags == D3D10_BIND_CONSTANT_BUFFER &&
           b10d.CPUAccessFlags == D3D10_CPU_ACCESS_WRITE && b10d.MiscFlags == 0);
    float *mapped = NULL;
    EXPECT(b10->lpVtbl->Map(b10, D3D10_MAP_WRITE_DISCARD, 0, (void **)&mapped) == S_OK && mapped);
    mapped[0] = 0.5f;
    b10->lpVtbl->Unmap(b10);
    D3D11_BUFFER_DESC sd = {.ByteWidth = 64, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    ID3D11Buffer *staging = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &sd, NULL, &staging) == S_OK);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)buffer);
    ID3D10Buffer *s10 = (ID3D10Buffer *)face_of((IUnknown *)staging, &IID_ID3D10Buffer, &IID_ID3D11Buffer, &failed);
    EXPECT(s10 && !failed);
    const float *read = NULL;
    EXPECT(s10->lpVtbl->Map(s10, D3D10_MAP_READ, 0, (void **)&read) == S_OK && read && read[0] == 0.5f);
    s10->lpVtbl->Unmap(s10);
    s10->lpVtbl->Release(s10);
    staging->lpVtbl->Release(staging);
    b10->lpVtbl->Release(b10);
    EXPECT(buffer->lpVtbl->Release(buffer) == 0);

    D3D11_BUFFER_DESC structured = {.ByteWidth = 64, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE,
        .MiscFlags = 0x40 /* BUFFER_STRUCTURED */, .StructureByteStride = 16};
    EXPECT(d->lpVtbl->CreateBuffer(d, &structured, NULL, &buffer) == S_OK);
    EXPECT(!face_of((IUnknown *)buffer, &IID_ID3D10Buffer, &IID_ID3D11Buffer, &failed));
    EXPECT(!face_of((IUnknown *)buffer, &IID_ID3D10DeviceChild, &IID_ID3D11Buffer, &failed));
    buffer->lpVtbl->Release(buffer);
    D3D11_BUFFER_DESC raw = {.ByteWidth = 64, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE,
        .MiscFlags = 0x20 /* BUFFER_ALLOW_RAW_VIEWS */};
    EXPECT(d->lpVtbl->CreateBuffer(d, &raw, NULL, &buffer) == S_OK);
    b10 = (ID3D10Buffer *)face_of((IUnknown *)buffer, &IID_ID3D10Buffer, &IID_ID3D11Buffer, &failed);
    EXPECT(b10 && !failed);
    b10->lpVtbl->GetDesc(b10, &b10d);
    EXPECT(b10d.BindFlags == D3D10_BIND_SHADER_RESOURCE && b10d.MiscFlags == 0);
    b10->lpVtbl->Release(b10);
    buffer->lpVtbl->Release(buffer);

    /* Textures: 2D with views of each kind; 1D and 3D; RESOURCE_CLAMP has no face. */
    D3D11_TEXTURE2D_DESC td = {.Width = 8, .Height = 8, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
        .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET};
    ID3D11Texture2D *texture = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &texture) == S_OK);
    ID3D10Texture2D *t10 = (ID3D10Texture2D *)face_of((IUnknown *)texture, &IID_ID3D10Texture2D, &IID_ID3D11Texture2D, &failed);
    EXPECT(t10 && !failed);
    t10->lpVtbl->GetType(t10, &dimension);
    EXPECT(dimension == D3D10_RESOURCE_DIMENSION_TEXTURE2D);
    D3D10_TEXTURE2D_DESC t10d;
    t10->lpVtbl->GetDesc(t10, &t10d);
    EXPECT(t10d.Width == 8 && t10d.Height == 8 && t10d.Format == DXGI_FORMAT_R8G8B8A8_UNORM && t10d.SampleDesc.Count == 1 &&
           t10d.BindFlags == (D3D10_BIND_SHADER_RESOURCE | D3D10_BIND_RENDER_TARGET) && t10d.MiscFlags == 0);
    EXPECT(!face_of((IUnknown *)texture, &IID_ID3D10Texture1D, &IID_ID3D11Texture2D, &failed));

    ID3D11ShaderResourceView *srv = NULL;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)texture, NULL, &srv) == S_OK);
    ID3D10ShaderResourceView1 *srv10 = (ID3D10ShaderResourceView1 *)face_of((IUnknown *)srv, &IID_ID3D10ShaderResourceView1,
        &IID_ID3D11ShaderResourceView, &failed);
    EXPECT(srv10 && !failed);
    ID3D10ShaderResourceView *srv10a = NULL;
    ID3D10View *view10 = NULL;
    EXPECT(srv->lpVtbl->QueryInterface(srv, &IID_ID3D10ShaderResourceView, (void **)&srv10a) == S_OK && (void *)srv10a == (void *)srv10);
    EXPECT(srv->lpVtbl->QueryInterface(srv, &IID_ID3D10View, (void **)&view10) == S_OK && (void *)view10 == (void *)srv10);
    srv10a->lpVtbl->Release(srv10a);
    view10->lpVtbl->Release(view10);
    D3D10_SHADER_RESOURCE_VIEW_DESC1 srv10d;
    srv10->lpVtbl->GetDesc1(srv10, &srv10d);
    EXPECT(srv10d.Format == DXGI_FORMAT_R8G8B8A8_UNORM && srv10d.ViewDimension == D3D10_1_SRV_DIMENSION_TEXTURE2D &&
           srv10d.Texture2D.MipLevels == 1);
    ID3D10Resource *resource10 = NULL;
    srv10->lpVtbl->GetResource(srv10, &resource10);
    EXPECT((void *)resource10 == (void *)t10);
    resource10->lpVtbl->Release(resource10);
    srv10->lpVtbl->Release(srv10);
    srv->lpVtbl->Release(srv);

    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)texture, NULL, &rtv) == S_OK);
    ID3D10RenderTargetView *rtv10 = (ID3D10RenderTargetView *)face_of((IUnknown *)rtv, &IID_ID3D10RenderTargetView,
        &IID_ID3D11RenderTargetView, &failed);
    EXPECT(rtv10 && !failed);
    D3D10_RENDER_TARGET_VIEW_DESC rtv10d;
    rtv10->lpVtbl->GetDesc(rtv10, &rtv10d);
    EXPECT(rtv10d.Format == DXGI_FORMAT_R8G8B8A8_UNORM && rtv10d.ViewDimension == D3D10_RTV_DIMENSION_TEXTURE2D);
    rtv10->lpVtbl->Release(rtv10);
    rtv->lpVtbl->Release(rtv);
    t10->lpVtbl->Release(t10);
    EXPECT(texture->lpVtbl->Release(texture) == 0);

    /* A depth texture array: its view's Direct3D 10 description has no Flags, the slices where they belong. */
    D3D11_TEXTURE2D_DESC dd = {.Width = 8, .Height = 8, .MipLevels = 1, .ArraySize = 4, .Format = DXGI_FORMAT_D32_FLOAT,
        .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_DEPTH_STENCIL};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &dd, NULL, &texture) == S_OK);
    D3D11_DEPTH_STENCIL_VIEW_DESC dsvd = {.Format = DXGI_FORMAT_D32_FLOAT, .ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY,
        .Flags = D3D11_DSV_READ_ONLY_DEPTH, .Texture2DArray = {.MipSlice = 0, .FirstArraySlice = 1, .ArraySize = 2}};
    ID3D11DepthStencilView *dsv = NULL;
    EXPECT(d->lpVtbl->CreateDepthStencilView(d, (ID3D11Resource *)texture, &dsvd, &dsv) == S_OK);
    ID3D10DepthStencilView *dsv10 = (ID3D10DepthStencilView *)face_of((IUnknown *)dsv, &IID_ID3D10DepthStencilView,
        &IID_ID3D11DepthStencilView, &failed);
    EXPECT(dsv10 && !failed);
    D3D10_DEPTH_STENCIL_VIEW_DESC dsv10d;
    memset(&dsv10d, 0xcc, sizeof(dsv10d));
    dsv10->lpVtbl->GetDesc(dsv10, &dsv10d);
    EXPECT(dsv10d.Format == DXGI_FORMAT_D32_FLOAT && dsv10d.ViewDimension == D3D10_DSV_DIMENSION_TEXTURE2DARRAY &&
           dsv10d.Texture2DArray.MipSlice == 0 && dsv10d.Texture2DArray.FirstArraySlice == 1 && dsv10d.Texture2DArray.ArraySize == 2);
    dsv10->lpVtbl->Release(dsv10);
    dsv->lpVtbl->Release(dsv);
    texture->lpVtbl->Release(texture);

    /* A cube texture's misc flag, the same bit in both numberings. */
    D3D11_TEXTURE2D_DESC cd = td;
    cd.ArraySize = 6;
    cd.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &cd, NULL, &texture) == S_OK);
    t10 = (ID3D10Texture2D *)face_of((IUnknown *)texture, &IID_ID3D10Texture2D, &IID_ID3D11Texture2D, &failed);
    EXPECT(t10 && !failed);
    t10->lpVtbl->GetDesc(t10, &t10d);
    EXPECT(t10d.ArraySize == 6 && t10d.MiscFlags == D3D10_RESOURCE_MISC_TEXTURECUBE);
    t10->lpVtbl->Release(t10);
    texture->lpVtbl->Release(texture);

    /* A keyed-mutex texture's misc flag in Direct3D 10's numbering; a RESOURCE_CLAMP texture has no face.
     * Tezhip's D3D11 makes neither yet (both unsupported), so these run where it does. */
    D3D11_TEXTURE2D_DESC kd = td;
    kd.MiscFlags = 0x100; /* SHARED_KEYEDMUTEX */
    if (d->lpVtbl->CreateTexture2D(d, &kd, NULL, &texture) == S_OK) {
        t10 = (ID3D10Texture2D *)face_of((IUnknown *)texture, &IID_ID3D10Texture2D, &IID_ID3D11Texture2D, &failed);
        EXPECT(t10 && !failed);
        t10->lpVtbl->GetDesc(t10, &t10d);
        EXPECT(t10d.MiscFlags == D3D10_RESOURCE_MISC_SHARED_KEYEDMUTEX);
        t10->lpVtbl->Release(t10);
        texture->lpVtbl->Release(texture);
    }
    kd.MiscFlags = 0x80; /* RESOURCE_CLAMP */
    if (d->lpVtbl->CreateTexture2D(d, &kd, NULL, &texture) == S_OK) {
        EXPECT(!face_of((IUnknown *)texture, &IID_ID3D10Texture2D, &IID_ID3D11Texture2D, &failed));
        texture->lpVtbl->Release(texture);
    }

    D3D11_TEXTURE1D_DESC t1d = {.Width = 16, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
        .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE};
    ID3D11Texture1D *texture1d = NULL;
    EXPECT(d->lpVtbl->CreateTexture1D(d, &t1d, NULL, &texture1d) == S_OK);
    ID3D10Texture1D *t110 = (ID3D10Texture1D *)face_of((IUnknown *)texture1d, &IID_ID3D10Texture1D, &IID_ID3D11Texture1D, &failed);
    EXPECT(t110 && !failed);
    D3D10_TEXTURE1D_DESC t110d;
    t110->lpVtbl->GetDesc(t110, &t110d);
    EXPECT(t110d.Width == 16 && t110d.Usage == D3D10_USAGE_STAGING);
    void *texels = NULL;
    EXPECT(t110->lpVtbl->Map(t110, 0, D3D10_MAP_READ_WRITE, 0, &texels) == S_OK && texels);
    t110->lpVtbl->Unmap(t110, 0);
    t110->lpVtbl->Release(t110);
    texture1d->lpVtbl->Release(texture1d);

    D3D11_TEXTURE3D_DESC t3d = {.Width = 4, .Height = 4, .Depth = 4, .MipLevels = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
        .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    ID3D11Texture3D *texture3d = NULL;
    EXPECT(d->lpVtbl->CreateTexture3D(d, &t3d, NULL, &texture3d) == S_OK);
    ID3D10Texture3D *t310 = (ID3D10Texture3D *)face_of((IUnknown *)texture3d, &IID_ID3D10Texture3D, &IID_ID3D11Texture3D, &failed);
    EXPECT(t310 && !failed);
    D3D10_MAPPED_TEXTURE3D box;
    EXPECT(t310->lpVtbl->Map(t310, 0, D3D10_MAP_READ, 0, &box) == S_OK && box.pData && box.RowPitch >= 16 && box.DepthPitch >= 64);
    t310->lpVtbl->Unmap(t310, 0);
    t310->lpVtbl->Release(t310);
    texture3d->lpVtbl->Release(texture3d);

    /* States: Direct3D 11's descriptions through Direct3D 10's; a blend state's Direct3D 10 description
     * from independent targets. */
    D3D11_SAMPLER_DESC smd = {.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT, .AddressU = D3D11_TEXTURE_ADDRESS_WRAP,
        .AddressV = D3D11_TEXTURE_ADDRESS_CLAMP, .AddressW = D3D11_TEXTURE_ADDRESS_MIRROR, .MaxAnisotropy = 1,
        .ComparisonFunc = D3D11_COMPARISON_NEVER, .MinLOD = 0.0f, .MaxLOD = 3.0f};
    ID3D11SamplerState *sampler = NULL;
    EXPECT(d->lpVtbl->CreateSamplerState(d, &smd, &sampler) == S_OK);
    ID3D10SamplerState *sm10 = (ID3D10SamplerState *)face_of((IUnknown *)sampler, &IID_ID3D10SamplerState, &IID_ID3D11SamplerState, &failed);
    EXPECT(sm10 && !failed);
    D3D10_SAMPLER_DESC sm10d;
    sm10->lpVtbl->GetDesc(sm10, &sm10d);
    EXPECT(sm10d.AddressV == D3D10_TEXTURE_ADDRESS_CLAMP && sm10d.AddressW == D3D10_TEXTURE_ADDRESS_MIRROR && sm10d.MaxLOD == 3.0f);
    sm10->lpVtbl->Release(sm10);
    sampler->lpVtbl->Release(sampler);

    D3D11_RASTERIZER_DESC rd = {.FillMode = D3D11_FILL_WIREFRAME, .CullMode = D3D11_CULL_FRONT, .DepthBias = 7, .DepthClipEnable = 1,
        .ScissorEnable = 1};
    ID3D11RasterizerState *raster = NULL;
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &rd, &raster) == S_OK);
    ID3D10RasterizerState *rs10 = (ID3D10RasterizerState *)face_of((IUnknown *)raster, &IID_ID3D10RasterizerState,
        &IID_ID3D11RasterizerState, &failed);
    EXPECT(rs10 && !failed);
    D3D10_RASTERIZER_DESC rs10d;
    rs10->lpVtbl->GetDesc(rs10, &rs10d);
    EXPECT(rs10d.FillMode == D3D10_FILL_WIREFRAME && rs10d.CullMode == D3D10_CULL_FRONT && rs10d.DepthBias == 7 && rs10d.ScissorEnable);
    rs10->lpVtbl->Release(rs10);
    raster->lpVtbl->Release(raster);

    D3D11_DEPTH_STENCIL_DESC dsd = {.DepthEnable = 1, .DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO, .DepthFunc = D3D11_COMPARISON_GREATER,
        .StencilEnable = 1, .StencilReadMask = 0x0f, .StencilWriteMask = 0xf0,
        .FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_INCR, D3D11_COMPARISON_ALWAYS},
        .BackFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_DECR, D3D11_COMPARISON_EQUAL}};
    ID3D11DepthStencilState *depth = NULL;
    EXPECT(d->lpVtbl->CreateDepthStencilState(d, &dsd, &depth) == S_OK);
    ID3D10DepthStencilState *ds10 = (ID3D10DepthStencilState *)face_of((IUnknown *)depth, &IID_ID3D10DepthStencilState,
        &IID_ID3D11DepthStencilState, &failed);
    EXPECT(ds10 && !failed);
    D3D10_DEPTH_STENCIL_DESC ds10d;
    ds10->lpVtbl->GetDesc(ds10, &ds10d);
    EXPECT(ds10d.DepthFunc == D3D10_COMPARISON_GREATER && ds10d.StencilWriteMask == 0xf0 && ds10d.BackFace.StencilPassOp == D3D10_STENCIL_OP_DECR &&
           ds10d.BackFace.StencilFunc == D3D10_COMPARISON_EQUAL);
    ds10->lpVtbl->Release(ds10);
    depth->lpVtbl->Release(depth);

    D3D11_BLEND_DESC bld = {.AlphaToCoverageEnable = 1, .IndependentBlendEnable = 1};
    for (int i = 0; i < 8; ++i) {
        bld.RenderTarget[i] = (D3D11_RENDER_TARGET_BLEND_DESC){!(i & 1), D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD,
            D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_MAX, (UINT8)(i + 1)};
    }
    ID3D11BlendState *blend = NULL;
    EXPECT(d->lpVtbl->CreateBlendState(d, &bld, &blend) == S_OK);
    ID3D10BlendState1 *bs10 = (ID3D10BlendState1 *)face_of((IUnknown *)blend, &IID_ID3D10BlendState1, &IID_ID3D11BlendState, &failed);
    EXPECT(bs10 && !failed);
    ID3D10BlendState *bs10a = NULL;
    EXPECT(blend->lpVtbl->QueryInterface(blend, &IID_ID3D10BlendState, (void **)&bs10a) == S_OK && (void *)bs10a == (void *)bs10);
    bs10a->lpVtbl->Release(bs10a);
    D3D10_BLEND_DESC bs10d;
    bs10->lpVtbl->GetDesc(bs10, &bs10d);
    EXPECT(bs10d.AlphaToCoverageEnable && bs10d.SrcBlend == D3D10_BLEND_SRC_ALPHA && bs10d.DestBlend == D3D10_BLEND_INV_SRC_ALPHA &&
           bs10d.BlendOpAlpha == D3D10_BLEND_OP_MAX);
    for (int i = 0; i < 8; ++i) EXPECT(bs10d.BlendEnable[i] == !(i & 1) && bs10d.RenderTargetWriteMask[i] == i + 1);
    D3D10_BLEND_DESC1 bs10d1;
    bs10->lpVtbl->GetDesc1(bs10, &bs10d1);
    EXPECT(bs10d1.IndependentBlendEnable && bs10d1.RenderTarget[2].BlendEnable == 1 && bs10d1.RenderTarget[3].BlendEnable == 0 &&
           bs10d1.RenderTarget[3].RenderTargetWriteMask == 4);
    bs10->lpVtbl->Release(bs10);
    blend->lpVtbl->Release(blend);

    /* Shaders and an input layout; a compute shader has no face. */
    size_t vs_size = 0, ps_size = 0, gs_size = 0, cs_size = 0;
    /* ps_plain: geometry.ps_main reads SV_ViewportArrayIndex, which host Vulkan's D3D11 devices are not opened for
     * (multiViewport). */
    void *vs_code = load("geometry.vs_main", &vs_size), *ps_code = load("geometry.ps_plain", &ps_size);
    void *gs_code = load("geometry.gs_pass", &gs_size), *cs_code = load("compute.cs_write", &cs_size);
    EXPECT(vs_code && ps_code && gs_code && cs_code);
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL;
    ID3D11GeometryShader *gs = NULL;
    ID3D11ComputeShader *cs = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs_code, vs_size, NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, ps_code, ps_size, NULL, &ps) == S_OK);
    EXPECT(d->lpVtbl->CreateComputeShader(d, cs_code, cs_size, NULL, &cs) == S_OK);
    IUnknown *face = face_of((IUnknown *)vs, &IID_ID3D10VertexShader, &IID_ID3D11VertexShader, &failed);
    EXPECT(face && !failed);
    face->lpVtbl->Release(face);
    face = face_of((IUnknown *)ps, &IID_ID3D10PixelShader, &IID_ID3D11PixelShader, &failed);
    EXPECT(face && !failed);
    face->lpVtbl->Release(face);
    EXPECT(!face_of((IUnknown *)vs, &IID_ID3D10PixelShader, &IID_ID3D11VertexShader, &failed));
    EXPECT(!face_of((IUnknown *)cs, &IID_ID3D10DeviceChild, &IID_ID3D11ComputeShader, &failed));
    if (d->lpVtbl->CreateGeometryShader(d, gs_code, gs_size, NULL, &gs) == S_OK) {
        face = face_of((IUnknown *)gs, &IID_ID3D10GeometryShader, &IID_ID3D11GeometryShader, &failed);
        EXPECT(face && !failed);
        face->lpVtbl->Release(face);
        gs->lpVtbl->Release(gs);
    }
    D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    ID3D11InputLayout *layout = NULL;
    EXPECT(d->lpVtbl->CreateInputLayout(d, &element, 1, vs_code, vs_size, &layout) == S_OK);
    face = face_of((IUnknown *)layout, &IID_ID3D10InputLayout, &IID_ID3D11InputLayout, &failed);
    EXPECT(face && !failed);
    face->lpVtbl->Release(face);
    layout->lpVtbl->Release(layout);
    vs->lpVtbl->Release(vs);
    ps->lpVtbl->Release(ps);
    cs->lpVtbl->Release(cs);

    /* A UAV has no face. */
    D3D11_TEXTURE2D_DESC ud = td;
    ud.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &ud, NULL, &texture) == S_OK);
    ID3D11UnorderedAccessView *uav = NULL;
    EXPECT(d->lpVtbl->CreateUnorderedAccessView(d, (ID3D11Resource *)texture, NULL, &uav) == S_OK);
    EXPECT(!face_of((IUnknown *)uav, &IID_ID3D10View, &IID_ID3D11UnorderedAccessView, &failed));
    uav->lpVtbl->Release(uav);
    texture->lpVtbl->Release(texture);

    /* Queries: an event's face; ID3D10Predicate on an occlusion predicate alone; the streams' queries have
     * none; pipeline statistics in Direct3D 10's 64 bytes. */
    D3D11_QUERY_DESC qd = {D3D11_QUERY_EVENT, 0};
    ID3D11Query *query = NULL;
    EXPECT(d->lpVtbl->CreateQuery(d, &qd, &query) == S_OK);
    ID3D10Query *q10 = (ID3D10Query *)face_of((IUnknown *)query, &IID_ID3D10Query, &IID_ID3D11Query, &failed);
    EXPECT(q10 && !failed);
    ID3D10Asynchronous *async10 = NULL;
    EXPECT(query->lpVtbl->QueryInterface(query, &IID_ID3D10Asynchronous, (void **)&async10) == S_OK && (void *)async10 == (void *)q10);
    async10->lpVtbl->Release(async10);
    EXPECT(!face_of((IUnknown *)query, &IID_ID3D10Predicate, &IID_ID3D11Query, &failed));
    D3D10_QUERY_DESC q10d;
    q10->lpVtbl->GetDesc(q10, &q10d);
    EXPECT(q10d.Query == D3D10_QUERY_EVENT && q10->lpVtbl->GetDataSize(q10) == sizeof(BOOL));
    q10->lpVtbl->End(q10);
    BOOL done = 0;
    HRESULT hr;
    hr = wait_data((ID3D10Asynchronous *)q10, &done, sizeof(done));
    EXPECT(hr == S_OK && done);
    q10->lpVtbl->Release(q10);
    query->lpVtbl->Release(query);

    qd.Query = D3D11_QUERY_OCCLUSION_PREDICATE;
    ID3D11Predicate *predicate = NULL;
    EXPECT(d->lpVtbl->CreatePredicate(d, &qd, &predicate) == S_OK);
    ID3D10Predicate *p10 = (ID3D10Predicate *)face_of((IUnknown *)predicate, &IID_ID3D10Predicate, &IID_ID3D11Predicate, &failed);
    EXPECT(p10 && !failed);
    p10->lpVtbl->Release(p10);
    predicate->lpVtbl->Release(predicate);

    qd.Query = D3D11_QUERY_SO_STATISTICS_STREAM0;
    if (d->lpVtbl->CreateQuery(d, &qd, &query) == S_OK) {
        EXPECT(!face_of((IUnknown *)query, &IID_ID3D10Query, &IID_ID3D11Query, &failed));
        query->lpVtbl->Release(query);
    }

    qd.Query = D3D11_QUERY_PIPELINE_STATISTICS;
    EXPECT(d->lpVtbl->CreateQuery(d, &qd, &query) == S_OK);
    q10 = (ID3D10Query *)face_of((IUnknown *)query, &IID_ID3D10Query, &IID_ID3D11Query, &failed);
    EXPECT(q10 && !failed);
    EXPECT(q10->lpVtbl->GetDataSize(q10) == sizeof(D3D10_QUERY_DATA_PIPELINE_STATISTICS));
    EXPECT(query->lpVtbl->GetDataSize(query) == sizeof(D3D11_QUERY_DATA_PIPELINE_STATISTICS));
    q10->lpVtbl->Begin(q10);
    q10->lpVtbl->End(q10);
    D3D10_QUERY_DATA_PIPELINE_STATISTICS stats;
    D3D11_QUERY_DATA_PIPELINE_STATISTICS stats11;
    hr = wait_data((ID3D10Asynchronous *)q10, &stats, sizeof(stats));
    EXPECT(hr == S_OK && stats.IAVertices == 0 && stats.PSInvocations == 0);
    EXPECT(q10->lpVtbl->GetData(q10, &stats11, sizeof(stats11), 0) == E_INVALIDARG);
    q10->lpVtbl->Release(q10);
    query->lpVtbl->Release(query);

    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    free(vs_code);
    free(ps_code);
    free(gs_code);
    free(cs_code);
    printf("d3d10 faces: ok\n");
    return 0;
}
