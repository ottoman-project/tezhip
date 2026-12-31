/* D3D11 device and object interfaces (src/d3d11/private.yugo and others):
 * - private data on the device (shared with its IDXGIDevice), the context, a buffer, a view and a
 *   state: bytes, interfaces held, null interfaces, removal, sizes and errors;
 * - an interface held in private data is released with its holder;
 * - sampler states are interned: the same description (as D3D11 keeps it) gives the same object while it lives;
 * - ID3D11DeviceContext1, drawing with tests/d3d11/output.hlsl's shaders on a 4x1 target: constant
 *   buffer windows (a read past one is zero), partial UpdateSubresource1 of a constant buffer with
 *   and without its flags, ClearView within a rectangle;
 * - ID3D11Device1: its immediate context, blend and rasterizer states made through their *1
 *   descriptions (the same objects as equal base descriptions give), logic operations and forced
 *   sample counts refused;
 * - ID3DUserDefinedAnnotation on immediate and deferred contexts; ID3D11Multithread on the immediate
 *   context alone, its lock nesting and holding another thread off; ID3D11Debug and ID3D11InfoQueue
 *   on a debug device alone;
 * - DXGI faces of resources: IDXGIResource on buffers and textures, IDXGISurface(1) on 2D textures of
 *   one subresource, sharing their private data, mapping through the immediate context; and
 *   IDXGIDevice::CreateSurface. */
#include <tezhip/d3d11.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

static const GUID guid = {0xfdb37466, 0x428f, 0x4edf, {0xa3, 0x7f, 0x9b, 0x1d, 0xf4, 0x88, 0xc5, 0xfc}};
static const GUID other = {0x2e5afac2, 0x87b5, 0x4c10, {0x9b, 0x4b, 0x89, 0xd7, 0xd1, 0x12, 0xe7, 0x2b}};

typedef HRESULT (STDMETHODCALLTYPE *get_fn)(void *, REFGUID, UINT *, void *);
typedef HRESULT (STDMETHODCALLTYPE *set_fn)(void *, REFGUID, UINT, const void *);
typedef HRESULT (STDMETHODCALLTYPE *set_interface_fn)(void *, REFGUID, const IUnknown *);

static void *load(const char *directory, const char *name, size_t *size) {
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

static ID3D11DeviceContext1 *ctx1;
static ID3D11Texture2D *staging_texture;
static ID3D11Texture2D *target_texture;

/* Pixel `x` of the 4x1 target, as RGBA8. */
static unsigned pixel(int x) {
    D3D11_MAPPED_SUBRESOURCE mapped;
    ctx1->lpVtbl->CopyResource(ctx1, (ID3D11Resource *)staging_texture, (ID3D11Resource *)target_texture);
    if (ctx1->lpVtbl->Map(ctx1, (ID3D11Resource *)staging_texture, 0, D3D11_MAP_READ, 0, &mapped) != S_OK) return 0xdeadbeef;
    unsigned value = ((const unsigned *)mapped.pData)[x];
    ctx1->lpVtbl->Unmap(ctx1, (ID3D11Resource *)staging_texture, 0);
    return value;
}

static ULONG refs(IUnknown *object) {
    object->lpVtbl->AddRef(object);
    return object->lpVtbl->Release(object);
}

/* The private data rules on one object, through its Get, Set and SetInterface methods; `held` is
 * an object to hold. */
static int check(void *object, get_fn get, set_fn set, set_interface_fn set_interface, IUnknown *held) {
    UINT size = 7;
    char bytes[16] = {0};
    IUnknown *pointer = (IUnknown *)0x1;
    EXPECT(get(object, &guid, &size, bytes) == DXGI_ERROR_NOT_FOUND && size == 0);
    EXPECT(get(object, &guid, NULL, bytes) == E_INVALIDARG);
    EXPECT(set(object, &guid, 0, NULL) == S_FALSE);
    /* Bytes: their size, copied out; too small a size asks for more. */
    EXPECT(set(object, &guid, 5, "tezhip") == S_OK);
    size = 0;
    EXPECT(get(object, &guid, &size, NULL) == S_OK && size == 5);
    size = 4;
    EXPECT(get(object, &guid, &size, bytes) == DXGI_ERROR_MORE_DATA && size == 5 && bytes[0] == 0);
    size = sizeof(bytes);
    EXPECT(get(object, &guid, &size, bytes) == S_OK && size == 5 && !memcmp(bytes, "tezhip", 5));
    EXPECT(set(object, &guid, ~0u, NULL) == S_OK);
    EXPECT(set(object, &guid, ~0u, NULL) == S_FALSE);
    /* A null interface is an entry of a pointer's size. */
    EXPECT(set_interface(object, &guid, NULL) == S_OK);
    size = sizeof(pointer);
    EXPECT(get(object, &guid, &size, &pointer) == S_OK && size == sizeof(pointer) && pointer == NULL);
    /* An interface is held while stored, and returned with a reference. */
    ULONG before = refs(held);
    EXPECT(set_interface(object, &guid, held) == S_OK && refs(held) == before + 1);
    EXPECT(set_interface(object, &guid, held) == S_OK && refs(held) == before + 1);
    EXPECT(set(object, &other, 3, "abc") == S_OK);
    size = sizeof(pointer);
    EXPECT(get(object, &guid, &size, &pointer) == S_OK && pointer == held && refs(held) == before + 2);
    pointer->lpVtbl->Release(pointer);
    /* Bytes replace it, releasing it. */
    EXPECT(set(object, &guid, 2, "xy") == S_OK && refs(held) == before);
    size = sizeof(bytes);
    EXPECT(get(object, &other, &size, bytes) == S_OK && size == 3 && !memcmp(bytes, "abc", 3));
    EXPECT(set_interface(object, &guid, held) == S_OK && refs(held) == before + 1);
    return 0;
}

#define CHECK(object, held)                                                                                    \
    EXPECT(!check((object), (get_fn)(object)->lpVtbl->GetPrivateData, (set_fn)(object)->lpVtbl->SetPrivateData,  \
                  (set_interface_fn)(object)->lpVtbl->SetPrivateDataInterface, (IUnknown *)(held)))

static int context1(ID3D11Device *d, ID3D11DeviceContext *ctx, const char *directory);
static int device1(ID3D11Device *d, ID3D11DeviceContext *ctx);
static int faces(ID3D11Device *d, ID3D11DeviceContext *ctx);
static int dxgi_faces(ID3D11Device *d, ID3D11DeviceContext *ctx);

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : "tests/d3d11";
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *d = NULL;
    ID3D11DeviceContext *ctx = NULL;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);

    D3D11_BUFFER_DESC bd = {64, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0, 0};
    ID3D11Buffer *buffer = NULL, *held = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &buffer) == S_OK);
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &held) == S_OK);
    D3D11_SHADER_RESOURCE_VIEW_DESC vd = {.Format = DXGI_FORMAT_R32_FLOAT, .ViewDimension = D3D11_SRV_DIMENSION_BUFFER};
    vd.Buffer.NumElements = 16;
    ID3D11ShaderResourceView *view = NULL;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)buffer, &vd, &view) == S_OK);
    D3D11_SAMPLER_DESC sd = {D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP,
                             D3D11_TEXTURE_ADDRESS_WRAP, 0, 1, D3D11_COMPARISON_NEVER, {0, 0, 0, 0}, 0, 3.402823466e+38f};
    ID3D11SamplerState *sampler = NULL, *same = NULL, *different = NULL;
    EXPECT(d->lpVtbl->CreateSamplerState(d, &sd, &sampler) == S_OK);

    /* Private data on each kind of object; the held buffer gains a reference from each. */
    CHECK(d, held);
    CHECK(ctx, held);
    CHECK(buffer, held);
    CHECK(view, held);
    CHECK(sampler, held);
    /* The device's IDXGIDevice shares its private data. */
    IDXGIDevice *dxgi = NULL;
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_IDXGIDevice, (void **)&dxgi) == S_OK);
    UINT size = 3;
    char bytes[4];
    EXPECT(dxgi->lpVtbl->GetPrivateData(dxgi, &other, &size, bytes) == S_OK && size == 3 && !memcmp(bytes, "abc", 3));
    dxgi->lpVtbl->Release(dxgi);

    /* Samplers: the same description gives the same object, another description another. D3D11 keeps a
     * sampler as it applies (Wine's test_create_sampler_state): a linear filter's MaxAnisotropy is no
     * difference, reported as 0. */
    EXPECT(d->lpVtbl->CreateSamplerState(d, &sd, &same) == S_OK && same == sampler);
    same->lpVtbl->Release(same);
    sd.MaxAnisotropy = 4;
    EXPECT(d->lpVtbl->CreateSamplerState(d, &sd, &same) == S_OK && same == sampler);
    D3D11_SAMPLER_DESC kept;
    same->lpVtbl->GetDesc(same, &kept);
    EXPECT(kept.MaxAnisotropy == 0);
    same->lpVtbl->Release(same);
    sd.MaxLOD = 2.0f;
    EXPECT(d->lpVtbl->CreateSamplerState(d, &sd, &different) == S_OK && different != sampler);
    different->lpVtbl->Release(different);

    /* Objects holding the buffer release it as they go: the view, sampler and buffer here. */
    ULONG holding = refs((IUnknown *)held);
    view->lpVtbl->Release(view);
    EXPECT(refs((IUnknown *)held) == holding - 1);
    EXPECT(sampler->lpVtbl->Release(sampler) == 0);
    EXPECT(refs((IUnknown *)held) == holding - 2);
    buffer->lpVtbl->Release(buffer);
    EXPECT(refs((IUnknown *)held) == holding - 3);
    if (context1(d, ctx, directory)) return 1;
    if (device1(d, ctx)) return 1;
    if (faces(d, ctx)) return 1;
    if (dxgi_faces(d, ctx)) return 1;
    /* The device's and context's go with the device. */
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->SetPrivateData(d, &guid, 0, NULL) == S_OK);
    EXPECT(refs((IUnknown *)held) == holding - 4);
    held->lpVtbl->Release(held);
    printf("interfaces: ok\n");
    return 0;
}

static int context1(ID3D11Device *d, ID3D11DeviceContext *ctx, const char *directory) {
    EXPECT(ctx->lpVtbl->QueryInterface(ctx, &IID_ID3D11DeviceContext1, (void **)&ctx1) == S_OK && (void *)ctx1 == (void *)ctx);
    size_t vs_size, ps_size;
    void *vs_code = load(directory, "output.vs_main", &vs_size), *ps_code = load(directory, "output.ps_color", &ps_size);
    EXPECT(vs_code && ps_code);
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs_code, vs_size, NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, ps_code, ps_size, NULL, &ps) == S_OK);
    const D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    ID3D11InputLayout *layout = NULL;
    EXPECT(d->lpVtbl->CreateInputLayout(d, &element, 1, vs_code, vs_size, &layout) == S_OK);
    const float corners[9] = {-1, -1, 0, -1, 3, 0, 3, -1, 0};
    D3D11_BUFFER_DESC vd = {sizeof(corners), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA vinit = {corners, 0, 0};
    ID3D11Buffer *vertices = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &vd, &vinit, &vertices) == S_OK);
    /* A 512-byte constant buffer: red at constant 0, green at constant 16 (byte 256). */
    float colors[128] = {0};
    colors[0] = 1, colors[3] = 1;
    colors[65] = 1, colors[67] = 1;
    D3D11_BUFFER_DESC cd = {sizeof(colors), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA cinit = {colors, 0, 0};
    ID3D11Buffer *constants = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &cd, &cinit, &constants) == S_OK);
    D3D11_TEXTURE2D_DESC td = {4, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target_texture) == S_OK);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging_texture) == S_OK);
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target_texture, NULL, &rtv) == S_OK);
    D3D11_RASTERIZER_DESC rd = {D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, FALSE};
    ID3D11RasterizerState *raster = NULL;
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &rd, &raster) == S_OK);
    UINT stride = 12, offset = 0;
    ctx1->lpVtbl->IASetInputLayout(ctx1, layout);
    ctx1->lpVtbl->IASetVertexBuffers(ctx1, 0, 1, &vertices, &stride, &offset);
    ctx1->lpVtbl->IASetPrimitiveTopology(ctx1, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx1->lpVtbl->VSSetShader(ctx1, vs, NULL, 0);
    ctx1->lpVtbl->PSSetShader(ctx1, ps, NULL, 0);
    ctx1->lpVtbl->RSSetState(ctx1, raster);
    ctx1->lpVtbl->OMSetRenderTargets(ctx1, 1, &rtv, NULL);
    D3D11_VIEWPORT viewport = {0, 0, 4, 1, 0, 1};
    ctx1->lpVtbl->RSSetViewports(ctx1, 1, &viewport);

    /* The whole buffer reads red; a window from constant 16 reads green, and says so. */
    ctx1->lpVtbl->PSSetConstantBuffers(ctx1, 0, 1, &constants);
    ctx1->lpVtbl->Draw(ctx1, 3, 0);
    EXPECT(pixel(0) == 0xff0000ff);
    UINT first = 16, count = 16, got_first = 7, got_count = 7;
    ctx1->lpVtbl->PSSetConstantBuffers1(ctx1, 0, 1, &constants, &first, &count);
    ctx1->lpVtbl->Draw(ctx1, 3, 0);
    EXPECT(pixel(1) == 0xff00ff00);
    ID3D11Buffer *bound = NULL;
    ctx1->lpVtbl->PSGetConstantBuffers1(ctx1, 0, 1, &bound, &got_first, &got_count);
    EXPECT(bound == constants && got_first == 16 && got_count == 16);
    bound->lpVtbl->Release(bound);
    /* A window past the buffer's end reads zeros there: constants 16 to 32 of a 32-constant
     * buffer read green, but one starting at 32 reads nothing. */
    first = 32;
    ctx1->lpVtbl->PSSetConstantBuffers1(ctx1, 0, 1, &constants, &first, &count);
    ctx1->lpVtbl->Draw(ctx1, 3, 0);
    EXPECT(pixel(2) == 0x00000000);

    /* UpdateSubresource1 of part of a constant buffer: constant 16 becomes blue, plainly, then
     * white with DISCARD (the rest undefined, constant 16 as written), then red with NO_OVERWRITE. */
    first = 16;
    ctx1->lpVtbl->PSSetConstantBuffers1(ctx1, 0, 1, &constants, &first, &count);
    const float blue[4] = {0, 0, 1, 1}, white[4] = {1, 1, 1, 1}, red[4] = {1, 0, 0, 1};
    D3D11_BOX box = {256, 0, 0, 272, 1, 1};
    ctx1->lpVtbl->UpdateSubresource1(ctx1, (ID3D11Resource *)constants, 0, &box, blue, 0, 0, 0);
    ctx1->lpVtbl->Draw(ctx1, 3, 0);
    EXPECT(pixel(3) == 0xffff0000);
    ctx1->lpVtbl->UpdateSubresource1(ctx1, (ID3D11Resource *)constants, 0, &box, white, 0, 0, D3D11_COPY_DISCARD);
    ctx1->lpVtbl->Draw(ctx1, 3, 0);
    EXPECT(pixel(0) == 0xffffffff);
    ctx1->lpVtbl->Flush(ctx1);
    (void)pixel(0);
    ctx1->lpVtbl->UpdateSubresource1(ctx1, (ID3D11Resource *)constants, 0, &box, red, 0, 0, D3D11_COPY_NO_OVERWRITE);
    ctx1->lpVtbl->Draw(ctx1, 3, 0);
    EXPECT(pixel(1) == 0xff0000ff);

    /* ClearView within one rectangle: pixels 1 and 2 only. */
    const float gray[4] = {0.502f, 0.502f, 0.502f, 1};
    const D3D11_RECT rect = {1, 0, 3, 1};
    ctx1->lpVtbl->ClearView(ctx1, (ID3D11View *)rtv, gray, &rect, 1);
    unsigned after[4];
    for (int x = 0; x < 4; x++) after[x] = pixel(x);
    if (after[0] != 0xff0000ff || after[1] != 0xff808080 || after[2] != 0xff808080 || after[3] != 0xff0000ff) {
        fprintf(stderr, "ClearView: %08x %08x %08x %08x\n", after[0], after[1], after[2], after[3]);
        return 1;
    }
    ctx1->lpVtbl->DiscardResource(ctx1, (ID3D11Resource *)constants);
    ctx1->lpVtbl->DiscardView(ctx1, (ID3D11View *)rtv);
    ctx1->lpVtbl->ClearState(ctx1);
    ctx1->lpVtbl->Release(ctx1);
    return 0;
}

static int device1(ID3D11Device *d, ID3D11DeviceContext *ctx) {
    ID3D11Device1 *d1 = NULL;
    ID3D11DeviceContext1 *immediate = NULL;
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_ID3D11Device1, (void **)&d1) == S_OK && (void *)d1 == (void *)d);
    d1->lpVtbl->GetImmediateContext1(d1, &immediate);
    EXPECT((void *)immediate == (void *)ctx);
    immediate->lpVtbl->Release(immediate);

    D3D11_BLEND_DESC1 bd1 = {FALSE, FALSE, {{TRUE, FALSE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD,
                                             D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_LOGIC_OP_NOOP, 15}}};
    ID3D11BlendState1 *blend1 = NULL, *again = NULL;
    ID3D11BlendState *blend = NULL;
    EXPECT(d1->lpVtbl->CreateBlendState1(d1, &bd1, &blend1) == S_OK && blend1);
    D3D11_BLEND_DESC bd = {FALSE, FALSE, {{TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE,
                                           D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, 15}}};
    EXPECT(d->lpVtbl->CreateBlendState(d, &bd, &blend) == S_OK && (void *)blend == (void *)blend1);
    EXPECT(blend->lpVtbl->QueryInterface(blend, &IID_ID3D11BlendState1, (void **)&again) == S_OK && again == blend1);
    D3D11_BLEND_DESC1 back;
    memset(&back, 0xff, sizeof(back));
    blend1->lpVtbl->GetDesc1(blend1, &back);
    EXPECT(back.RenderTarget[0].BlendEnable && !back.RenderTarget[0].LogicOpEnable && back.RenderTarget[0].LogicOp == D3D11_LOGIC_OP_NOOP &&
           back.RenderTarget[0].SrcBlend == D3D11_BLEND_SRC_ALPHA && back.RenderTarget[0].RenderTargetWriteMask == 15);
    again->lpVtbl->Release(again);
    blend->lpVtbl->Release(blend);
    EXPECT(blend1->lpVtbl->Release(blend1) == 0);
    bd1.RenderTarget[0].BlendEnable = FALSE;
    bd1.RenderTarget[0].LogicOpEnable = TRUE;
    bd1.RenderTarget[0].LogicOp = D3D11_LOGIC_OP_XOR;
    /* Logic operations on Metal (tests/d3d11/logic.c), none on host Vulkan. */
    const char *where = getenv("TEZHIP_D3D11_TARGET");
#if defined(__linux__) || defined(HOST_LINUX)
    const int native = 1;
    (void)where;
#else
    const int native = !where || strcmp(where, "vulkan");    /* Metal; MoltenVK has none */
#endif
    blend1 = NULL;
    EXPECT(d1->lpVtbl->CreateBlendState1(d1, &bd1, &blend1) == (native ? S_OK : E_INVALIDARG) && !blend1 == !native);
    if (blend1) EXPECT(blend1->lpVtbl->Release(blend1) == 0);

    D3D11_RASTERIZER_DESC1 rd1 = {D3D11_FILL_SOLID, D3D11_CULL_FRONT, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, FALSE, 0};
    ID3D11RasterizerState1 *raster1 = NULL;
    EXPECT(d1->lpVtbl->CreateRasterizerState1(d1, &rd1, &raster1) == S_OK && raster1);
    D3D11_RASTERIZER_DESC1 rback;
    memset(&rback, 0xff, sizeof(rback));
    raster1->lpVtbl->GetDesc1(raster1, &rback);
    EXPECT(rback.CullMode == D3D11_CULL_FRONT && rback.DepthClipEnable && rback.ForcedSampleCount == 0);
    raster1->lpVtbl->Release(raster1);
    /* Forced sample counts on Metal (tests/d3d11/forced.c), none on host Vulkan. */
    rd1.ForcedSampleCount = 4;
    raster1 = NULL;
    EXPECT(d1->lpVtbl->CreateRasterizerState1(d1, &rd1, &raster1) == (native ? S_OK : E_INVALIDARG) && !raster1 == !native);
    if (raster1) {
        raster1->lpVtbl->GetDesc1(raster1, &rback);
        EXPECT(rback.ForcedSampleCount == 4);
        raster1->lpVtbl->Release(raster1);
    }

    /* Format support, each flag as its use checks it: typed buffer views in the formats the targets
     * read as texels (not sRGB or packed); typed UAVs, read-write, in the formats Metal reads and
     * writes in one shader, with their stores, loads of R32 (and on Metal of D3D11.3's additional
     * formats), and atomics on R32 UINT and SINT; the input layout's formats. */
    struct { DXGI_FORMAT format; UINT all, none, all2, none2; } formats[] = {
        {DXGI_FORMAT_R32_UINT, D3D11_FORMAT_SUPPORT_BUFFER | D3D11_FORMAT_SUPPORT_IA_VERTEX_BUFFER | D3D11_FORMAT_SUPPORT_IA_INDEX_BUFFER |
             D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW, 0,
         D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD | D3D11_FORMAT_SUPPORT2_UAV_TYPED_STORE | D3D11_FORMAT_SUPPORT2_UAV_ATOMIC_ADD |
             D3D11_FORMAT_SUPPORT2_UAV_ATOMIC_COMPARE_STORE_OR_COMPARE_EXCHANGE, 0},
        {DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_FORMAT_SUPPORT_BUFFER | D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW |
             D3D11_FORMAT_SUPPORT_RENDER_TARGET | D3D11_FORMAT_SUPPORT_BLENDABLE | D3D11_FORMAT_SUPPORT_IA_VERTEX_BUFFER, 0,
         D3D11_FORMAT_SUPPORT2_UAV_TYPED_STORE, D3D11_FORMAT_SUPPORT2_UAV_ATOMIC_ADD},
        {DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, D3D11_FORMAT_SUPPORT_RENDER_TARGET,
         D3D11_FORMAT_SUPPORT_BUFFER | D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW, 0, D3D11_FORMAT_SUPPORT2_UAV_TYPED_STORE},
        {DXGI_FORMAT_R16G16_FLOAT, D3D11_FORMAT_SUPPORT_BUFFER | D3D11_FORMAT_SUPPORT_IA_VERTEX_BUFFER |
             D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW, 0,
         D3D11_FORMAT_SUPPORT2_UAV_TYPED_STORE, D3D11_FORMAT_SUPPORT2_UAV_ATOMIC_ADD},
        {DXGI_FORMAT_B5G6R5_UNORM, D3D11_FORMAT_SUPPORT_TEXTURE2D, D3D11_FORMAT_SUPPORT_BUFFER | D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW, 0, ~0u},
        {DXGI_FORMAT_R32G32B32_FLOAT, D3D11_FORMAT_SUPPORT_IA_VERTEX_BUFFER, 0, 0, 0},
        {DXGI_FORMAT_BC1_UNORM, D3D11_FORMAT_SUPPORT_SHADER_SAMPLE, D3D11_FORMAT_SUPPORT_BUFFER | D3D11_FORMAT_SUPPORT_IA_VERTEX_BUFFER, 0, ~0u},
        {DXGI_FORMAT_D32_FLOAT, D3D11_FORMAT_SUPPORT_DEPTH_STENCIL, D3D11_FORMAT_SUPPORT_BUFFER | D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW, 0, ~0u},
    };
    for (size_t k = 0; k < sizeof(formats) / sizeof(formats[0]); k++) {
        UINT support = 0;
        EXPECT(d->lpVtbl->CheckFormatSupport(d, formats[k].format, &support) == S_OK);
        EXPECT((support & formats[k].all) == formats[k].all && !(support & formats[k].none));
        D3D11_FEATURE_DATA_FORMAT_SUPPORT2 support2 = {formats[k].format, 0xffffffffu};
        EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_FORMAT_SUPPORT2, &support2, sizeof(support2)) == S_OK);
        EXPECT((support2.OutFormatSupport2 & formats[k].all2) == formats[k].all2 && !(support2.OutFormatSupport2 & formats[k].none2));
        /* R8G8B8A8_UNORM, one of D3D11.3's additional formats: typed UAV loads on Metal alone. */
        if (formats[k].format == DXGI_FORMAT_R8G8B8A8_UNORM)
            EXPECT(!(support2.OutFormatSupport2 & D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD) == !native);
    }
    UINT unknown_support = 7;
    EXPECT(d->lpVtbl->CheckFormatSupport(d, (DXGI_FORMAT)200, &unknown_support) == E_FAIL && unknown_support == 0);

    /* D3D11.1's options as Tezhip meets them; WRITE_NO_OVERWRITE on a dynamic constant buffer. */
    D3D11_FEATURE_DATA_D3D11_OPTIONS options;
    memset(&options, 0xff, sizeof(options));
    EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_D3D11_OPTIONS, &options, sizeof(options)) == S_OK);
    EXPECT(!options.OutputMergerLogicOp == !native && options.ClearView && options.ConstantBufferOffsetting && options.ConstantBufferPartialUpdate &&
           options.MapNoOverwriteOnDynamicConstantBuffer && !options.UAVOnlyRenderingForcedSampleCount == !native);
    D3D11_BUFFER_DESC dd = {256, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    ID3D11Buffer *dynamic = NULL;
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(d->lpVtbl->CreateBuffer(d, &dd, NULL, &dynamic) == S_OK);
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)dynamic, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) == S_OK);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)dynamic, 0);
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)dynamic, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped) == S_OK);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)dynamic, 0);
    dynamic->lpVtbl->Release(dynamic);
    d1->lpVtbl->Release(d1);
    return 0;
}

static volatile int entered;

static void *enter_and_leave(void *argument) {
    ID3D11Multithread *multithread = argument;
    multithread->lpVtbl->Enter(multithread);
    entered = 1;
    multithread->lpVtbl->Leave(multithread);
    return NULL;
}

static int faces(ID3D11Device *d, ID3D11DeviceContext *ctx) {
    /* ID3D11Multithread: the immediate context's alone; Enter nests, and holds another thread off
     * until the last Leave. */
    ID3D11Multithread *multithread = NULL;
    void *none = NULL;
    EXPECT(ctx->lpVtbl->QueryInterface(ctx, &IID_ID3D11Multithread, (void **)&multithread) == S_OK && multithread);
    EXPECT(multithread->lpVtbl->GetMultithreadProtected(multithread) == FALSE);
    EXPECT(multithread->lpVtbl->SetMultithreadProtected(multithread, TRUE) == FALSE);
    EXPECT(multithread->lpVtbl->SetMultithreadProtected(multithread, FALSE) == TRUE);
    multithread->lpVtbl->Enter(multithread);
    multithread->lpVtbl->Enter(multithread);
    pthread_t other;
    EXPECT(pthread_create(&other, NULL, enter_and_leave, multithread) == 0);
    multithread->lpVtbl->Leave(multithread);
    usleep(50000);
    EXPECT(!entered);
    multithread->lpVtbl->Leave(multithread);
    EXPECT(pthread_join(other, NULL) == 0 && entered);
    multithread->lpVtbl->Release(multithread);

    /* Annotations: no profiling tool, so -1 and FALSE; the face forwards to its context. */
    ID3D11DeviceContext *deferred = NULL, *back = NULL;
    EXPECT(d->lpVtbl->CreateDeferredContext(d, 0, &deferred) == S_OK);
    EXPECT(deferred->lpVtbl->QueryInterface(deferred, &IID_ID3D11Multithread, &none) == E_NOINTERFACE && !none);
    ID3D11DeviceContext *contexts[2] = {ctx, deferred};
    for (int i = 0; i < 2; i++) {
        ID3DUserDefinedAnnotation *annotation = NULL;
        ULONG before = refs((IUnknown *)contexts[i]);
        EXPECT(contexts[i]->lpVtbl->QueryInterface(contexts[i], &IID_ID3DUserDefinedAnnotation, (void **)&annotation) == S_OK && annotation);
        EXPECT(refs((IUnknown *)contexts[i]) == before + 1);
        const unsigned short name[] = {'k', 0};
        EXPECT(annotation->lpVtbl->BeginEvent(annotation, name) == -1 && annotation->lpVtbl->EndEvent(annotation) == -1);
        annotation->lpVtbl->SetMarker(annotation, name);
        EXPECT(!annotation->lpVtbl->GetStatus(annotation));
        EXPECT(annotation->lpVtbl->QueryInterface(annotation, &IID_ID3D11DeviceContext, (void **)&back) == S_OK && back == contexts[i]);
        back->lpVtbl->Release(back);
        annotation->lpVtbl->Release(annotation);
        EXPECT(refs((IUnknown *)contexts[i]) == before);
    }
    deferred->lpVtbl->Release(deferred);

    /* Debug interfaces: not on this device, but on one made with D3D11_CREATE_DEVICE_DEBUG. */
    void *face = NULL;
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_ID3D11Debug, &face) == E_NOINTERFACE && !face);
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_ID3D11InfoQueue, &face) == E_NOINTERFACE && !face);
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *debug_device = NULL;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_DEBUG, &level, 1, D3D11_SDK_VERSION, &debug_device,
                             NULL, NULL) == S_OK);
    ID3D11Debug *debug = NULL;
    ID3D11InfoQueue *queue = NULL;
    EXPECT(debug_device->lpVtbl->QueryInterface(debug_device, &IID_ID3D11Debug, (void **)&debug) == S_OK && debug);
    EXPECT(debug_device->lpVtbl->QueryInterface(debug_device, &IID_ID3D11InfoQueue, (void **)&queue) == S_OK && queue);
    EXPECT(debug->lpVtbl->SetFeatureMask(debug, 2) == S_OK && debug->lpVtbl->GetFeatureMask(debug) == 2);
    EXPECT(debug->lpVtbl->ReportLiveDeviceObjects(debug, D3D11_RLDO_DETAIL) == S_OK);
    EXPECT(queue->lpVtbl->PushEmptyStorageFilter(queue) == S_OK && queue->lpVtbl->GetNumStoredMessages(queue) == 0);
    EXPECT(queue->lpVtbl->SetBreakOnSeverity(queue, D3D11_MESSAGE_SEVERITY_ERROR, TRUE) == S_OK);
    queue->lpVtbl->PopStorageFilter(queue);
    ID3D11Device *owner = NULL;
    EXPECT(queue->lpVtbl->QueryInterface(queue, &IID_ID3D11Device, (void **)&owner) == S_OK && owner == debug_device);
    owner->lpVtbl->Release(owner);
    queue->lpVtbl->Release(queue);
    debug->lpVtbl->Release(debug);
    EXPECT(debug_device->lpVtbl->Release(debug_device) == 0);
    return 0;
}

static int dxgi_faces(ID3D11Device *d, ID3D11DeviceContext *ctx) {
    D3D11_TEXTURE2D_DESC td = {4, 2, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0,
                               D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE, 0};
    ID3D11Texture2D *texture = NULL, *levels = NULL, *back = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &texture) == S_OK);
    IDXGISurface *surface = NULL;
    IDXGISurface1 *surface1 = NULL;
    IDXGIResource *resource = NULL;
    ULONG before = refs((IUnknown *)texture);
    EXPECT(texture->lpVtbl->QueryInterface(texture, &IID_IDXGISurface, (void **)&surface) == S_OK && surface);
    EXPECT(refs((IUnknown *)texture) == before + 1);
    EXPECT(surface->lpVtbl->QueryInterface(surface, &IID_IDXGISurface1, (void **)&surface1) == S_OK && (void *)surface1 == (void *)surface);
    surface1->lpVtbl->Release(surface1);
    EXPECT(surface->lpVtbl->QueryInterface(surface, &IID_ID3D11Texture2D, (void **)&back) == S_OK && back == texture);
    back->lpVtbl->Release(back);
    EXPECT(texture->lpVtbl->QueryInterface(texture, &IID_IDXGIResource, (void **)&resource) == S_OK && resource);
    DXGI_SURFACE_DESC sd;
    EXPECT(surface->lpVtbl->GetDesc(surface, &sd) == S_OK && sd.Width == 4 && sd.Height == 2 && sd.Format == DXGI_FORMAT_R8G8B8A8_UNORM);
    /* Parent and device: the device's. */
    IDXGIDevice *dxgi = NULL, *parent = NULL;
    ID3D11Device *device = NULL;
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_IDXGIDevice, (void **)&dxgi) == S_OK);
    EXPECT(surface->lpVtbl->GetParent(surface, &IID_IDXGIDevice, (void **)&parent) == S_OK && parent == dxgi);
    parent->lpVtbl->Release(parent);
    EXPECT(resource->lpVtbl->GetDevice(resource, &IID_ID3D11Device, (void **)&device) == S_OK && device == d);
    device->lpVtbl->Release(device);
    /* Private data: the texture's. */
    UINT size = 3;
    char bytes[4];
    EXPECT(texture->lpVtbl->SetPrivateData(texture, &guid, 3, "dx!") == S_OK);
    EXPECT(surface->lpVtbl->GetPrivateData(surface, &guid, &size, bytes) == S_OK && size == 3 && !memcmp(bytes, "dx!", 3));
    /* Map: written through the surface, read through the texture. */
    DXGI_MAPPED_RECT rect;
    EXPECT(surface->lpVtbl->Map(surface, &rect, DXGI_MAP_WRITE) == S_OK && rect.pBits && rect.Pitch >= 16);
    rect.pBits[0] = 0x5a;
    rect.pBits[rect.Pitch] = 0xa5;
    EXPECT(surface->lpVtbl->Unmap(surface) == S_OK);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)texture, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    EXPECT(((unsigned char *)mapped.pData)[0] == 0x5a && ((unsigned char *)mapped.pData)[mapped.RowPitch] == 0xa5);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)texture, 0);
    EXPECT(resource->lpVtbl->SetEvictionPriority(resource, 0xa0000000u) == S_OK);
    UINT priority = 0;
    EXPECT(resource->lpVtbl->GetEvictionPriority(resource, &priority) == S_OK && priority == 0xa0000000u);
    resource->lpVtbl->Release(resource);
    surface->lpVtbl->Release(surface);
    EXPECT(refs((IUnknown *)texture) == before);
    texture->lpVtbl->Release(texture);

    /* Two levels: a resource, no surface. */
    td.MipLevels = 2;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &levels) == S_OK);
    void *none = NULL;
    EXPECT(levels->lpVtbl->QueryInterface(levels, &IID_IDXGISurface, &none) == E_NOINTERFACE && !none);
    EXPECT(levels->lpVtbl->QueryInterface(levels, &IID_IDXGIResource, (void **)&resource) == S_OK);
    resource->lpVtbl->Release(resource);
    levels->lpVtbl->Release(levels);

    /* A buffer is a resource; its usage from its bindings. */
    D3D11_BUFFER_DESC bd = {64, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0, 0};
    ID3D11Buffer *buffer = NULL;
    DXGI_USAGE usage = 0;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &buffer) == S_OK);
    EXPECT(buffer->lpVtbl->QueryInterface(buffer, &IID_IDXGIResource, (void **)&resource) == S_OK);
    EXPECT(resource->lpVtbl->GetUsage(resource, &usage) == S_OK && usage == DXGI_USAGE_SHADER_INPUT);
    EXPECT(buffer->lpVtbl->QueryInterface(buffer, &IID_IDXGISurface, &none) == E_NOINTERFACE);
    resource->lpVtbl->Release(resource);
    buffer->lpVtbl->Release(buffer);

    /* CreateSurface: textures of the description, as surfaces. */
    IDXGISurface *made[2] = {NULL, NULL};
    sd.Width = 8;
    sd.Height = 8;
    EXPECT(dxgi->lpVtbl->CreateSurface(dxgi, &sd, 2, DXGI_USAGE_RENDER_TARGET_OUTPUT, NULL, made) == S_OK && made[0] && made[1]);
    EXPECT(made[0]->lpVtbl->QueryInterface(made[0], &IID_ID3D11Texture2D, (void **)&back) == S_OK);
    back->lpVtbl->GetDesc(back, &td);
    EXPECT(td.Width == 8 && td.BindFlags == D3D11_BIND_RENDER_TARGET && td.Usage == D3D11_USAGE_DEFAULT);
    back->lpVtbl->Release(back);
    EXPECT(made[0]->lpVtbl->Release(made[0]) == 0 && made[1]->lpVtbl->Release(made[1]) == 0);
    dxgi->lpVtbl->Release(dxgi);
    return 0;
}
