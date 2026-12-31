/* Direct3D 10's own rules (src/d3d11/d3d10_device.yugo), through libtezhip_d3d10's entry points,
 * each one Wine's Direct3D 10 tests check (X12, X13):
 * - creation: the device's pointer is required (E_INVALIDARG, where Direct3D 11 answers S_FALSE), also beside a
 *   swap chain, which is then cleared; an unknown driver type is E_INVALIDARG, a known one Tezhip lacks
 *   DXGI_ERROR_UNSUPPORTED; TEZHIP_D3D10_CREATE_DEVICE_PRIVATE makes 10_0 and 10_1 at Tezhip's private level, which
 *   the device answers, and 9_x for real;
 * - a device made without an adapter has a DXGI 1.0 factory (IDXGIFactory, not IDXGIFactory1);
 * - a debug device answers ID3D10Debug (its settings kept), ID3D10InfoQueue (no messages) and ID3D10SwitchToRef (no
 *   reference rasterizer), a plain one none of them;
 * - a Direct3D 10 blend description reports IndependentBlendEnable through ID3D11BlendState only where its
 *   targets differ;
 * - 10_0's rules on a device standing for 10_0, 10.1's on one standing for 10_1: SHADER_GATHER format support,
 *   cube textures of one cube, and copies between textures of one format family alone (BC1 as R32G32_UINT and
 *   R9G9B9E5_SHAREDEXP as R32_UINT are 10.1's), none into a depth-stencil texture from another texture. */
#include <tezhip/d3d10.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

static ULONG refs(IUnknown *u) { u->lpVtbl->AddRef(u); return u->lpVtbl->Release(u); }

/* A device standing for 10_0 (D3D10CreateDevice) or 10_1 (D3D10CreateDevice1), made at Tezhip's private level. */
static ID3D10Device *make_device(int level10_1, UINT flags) {
    if (level10_1) {
        ID3D10Device1 *device = NULL;
        if (FAILED(D3D10CreateDevice1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, flags | TEZHIP_D3D10_CREATE_DEVICE_PRIVATE,
                D3D10_FEATURE_LEVEL_10_1, D3D10_1_SDK_VERSION, &device))) return NULL;
        return (ID3D10Device *)device;
    }
    ID3D10Device *device = NULL;
    if (FAILED(D3D10CreateDevice(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, flags | TEZHIP_D3D10_CREATE_DEVICE_PRIVATE, D3D10_SDK_VERSION,
            &device))) return NULL;
    return device;
}

/* A 2D texture of one level and slice, its first row (or block row) `data`. */
static ID3D10Texture2D *make_texture(ID3D10Device *device, DXGI_FORMAT format, UINT side, UINT bind, UINT misc, UINT slices,
    const void *data, UINT pitch) {
    D3D10_TEXTURE2D_DESC desc = {side, side, 1, slices, format, {1, 0}, D3D10_USAGE_DEFAULT, bind, 0, misc};
    D3D10_SUBRESOURCE_DATA initial = {data, pitch, 0};
    ID3D10Texture2D *texture = NULL;
    if (FAILED(device->lpVtbl->CreateTexture2D(device, &desc, data ? &initial : NULL, &texture))) return NULL;
    return texture;
}

/* The first `size` bytes of a texture's first subresource, through a staging copy. */
static int read_back(ID3D10Device *device, ID3D10Texture2D *texture, void *out, size_t size) {
    D3D10_TEXTURE2D_DESC desc;
    texture->lpVtbl->GetDesc(texture, &desc);
    desc.Usage = D3D10_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D10_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ID3D10Texture2D *staging = NULL;
    if (FAILED(device->lpVtbl->CreateTexture2D(device, &desc, NULL, &staging))) return 0;
    device->lpVtbl->CopyResource(device, (ID3D10Resource *)staging, (ID3D10Resource *)texture);
    D3D10_MAPPED_TEXTURE2D mapped;
    int read = SUCCEEDED(staging->lpVtbl->Map(staging, 0, D3D10_MAP_READ, 0, &mapped));
    if (read) {
        memcpy(out, mapped.pData, size);
        staging->lpVtbl->Unmap(staging, 0);
    }
    staging->lpVtbl->Release(staging);
    return read;
}

/* One level's rules: gather support, cube textures, copies. */
static int level_rules(int level10_1) {
    ID3D10Device *device = make_device(level10_1, 0);
    EXPECT(device);

    UINT support = 0;
    EXPECT(device->lpVtbl->CheckFormatSupport(device, DXGI_FORMAT_R8G8B8A8_UNORM, &support) == S_OK);
    EXPECT(!!(support & D3D10_FORMAT_SUPPORT_SHADER_SAMPLE));
    EXPECT(!!(support & D3D10_FORMAT_SUPPORT_SHADER_GATHER) == level10_1);

    ID3D10Texture2D *cube = make_texture(device, DXGI_FORMAT_R8G8B8A8_UNORM, 4, D3D10_BIND_SHADER_RESOURCE, D3D10_RESOURCE_MISC_TEXTURECUBE, 6,
        NULL, 0);
    EXPECT(cube);
    cube->lpVtbl->Release(cube);
    ID3D10Texture2D *cubes = make_texture(device, DXGI_FORMAT_R8G8B8A8_UNORM, 4, D3D10_BIND_SHADER_RESOURCE, D3D10_RESOURCE_MISC_TEXTURECUBE, 12,
        NULL, 0);
    EXPECT(!!cubes == level10_1);
    if (cubes) cubes->lpVtbl->Release(cubes);

    /* A BC1 block as an R32G32_UINT texel: 10.1's. */
    static const unsigned char zeros[64];
    static const unsigned int block[2] = {0x12345678u, 0x9abcdef0u};
    ID3D10Texture2D *compressed = make_texture(device, DXGI_FORMAT_BC1_UNORM, 4, D3D10_BIND_SHADER_RESOURCE, 0, 1, block, 8);
    ID3D10Texture2D *texel = make_texture(device, DXGI_FORMAT_R32G32_UINT, 1, D3D10_BIND_SHADER_RESOURCE, 0, 1, zeros, 8);
    EXPECT(compressed && texel);
    device->lpVtbl->CopyResource(device, (ID3D10Resource *)texel, (ID3D10Resource *)compressed);
    unsigned int got[2] = {1, 1};
    EXPECT(read_back(device, texel, got, sizeof(got)));
    EXPECT(level10_1 ? got[0] == block[0] && got[1] == block[1] : got[0] == 0 && got[1] == 0);
    ID3D10Texture2D *texel2 = make_texture(device, DXGI_FORMAT_R32G32_UINT, 1, D3D10_BIND_SHADER_RESOURCE, 0, 1, zeros, 8);
    EXPECT(texel2);
    device->lpVtbl->CopySubresourceRegion(device, (ID3D10Resource *)texel2, 0, 0, 0, 0, (ID3D10Resource *)compressed, 0, NULL);
    got[0] = got[1] = 1;
    EXPECT(read_back(device, texel2, got, sizeof(got)));
    EXPECT(level10_1 ? got[0] == block[0] : got[0] == 0);
    texel2->lpVtbl->Release(texel2);
    texel->lpVtbl->Release(texel);
    compressed->lpVtbl->Release(compressed);

    /* R9G9B9E5_SHAREDEXP as R32_UINT: 10.1's. */
    static const unsigned int shared_exponent = 0x8badf00du;
    ID3D10Texture2D *packed = make_texture(device, DXGI_FORMAT_R9G9B9E5_SHAREDEXP, 1, D3D10_BIND_SHADER_RESOURCE, 0, 1, &shared_exponent, 4);
    ID3D10Texture2D *word = make_texture(device, DXGI_FORMAT_R32_UINT, 1, D3D10_BIND_SHADER_RESOURCE, 0, 1, zeros, 4);
    EXPECT(packed && word);
    device->lpVtbl->CopyResource(device, (ID3D10Resource *)word, (ID3D10Resource *)packed);
    unsigned int value = 1;
    EXPECT(read_back(device, word, &value, sizeof(value)));
    EXPECT(value == (level10_1 ? shared_exponent : 0));
    word->lpVtbl->Release(word);
    packed->lpVtbl->Release(packed);

    /* Into a depth-stencil texture from a colour one: 10.1's (and Direct3D 11's). The other way is both's. */
    static const unsigned short depths[16] = {0x1111, 0x2222, 0x3333, 0x4444, 0x5555, 0x6666, 0x7777, 0x8888,
                                              0x9999, 0xaaaa, 0xbbbb, 0xcccc, 0xdddd, 0xeeee, 0xffff, 0x0101};
    ID3D10Texture2D *colour = make_texture(device, DXGI_FORMAT_R16_TYPELESS, 4, D3D10_BIND_SHADER_RESOURCE, 0, 1, depths, 8);
    ID3D10Texture2D *depth = make_texture(device, DXGI_FORMAT_R16_TYPELESS, 4, D3D10_BIND_DEPTH_STENCIL, 0, 1, zeros, 8);
    EXPECT(colour && depth);
    device->lpVtbl->CopyResource(device, (ID3D10Resource *)depth, (ID3D10Resource *)colour);
    unsigned short first[4] = {1, 1, 1, 1};
    EXPECT(read_back(device, depth, first, sizeof(first)));
    EXPECT(first[0] == (level10_1 ? depths[0] : 0) && first[3] == (level10_1 ? depths[3] : 0));
    ID3D10Texture2D *back = make_texture(device, DXGI_FORMAT_R16_TYPELESS, 4, D3D10_BIND_SHADER_RESOURCE, 0, 1, zeros, 8);
    EXPECT(back);
    device->lpVtbl->CopyResource(device, (ID3D10Resource *)back, (ID3D10Resource *)depth);
    first[0] = 1;
    EXPECT(read_back(device, back, first, sizeof(first)));
    EXPECT(first[0] == (level10_1 ? depths[0] : 0));
    back->lpVtbl->Release(back);
    depth->lpVtbl->Release(depth);
    colour->lpVtbl->Release(colour);

    EXPECT(device->lpVtbl->Release(device) == 0);
    return 0;
}

int main(void) {
    /* Creation. */
    ID3D10Device *device = (ID3D10Device *)1;
    ID3D10Device1 *d = (ID3D10Device1 *)1;
    EXPECT(D3D10CreateDevice(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, TEZHIP_D3D10_CREATE_DEVICE_PRIVATE, D3D10_SDK_VERSION, NULL)
           == E_INVALIDARG);
    EXPECT(D3D10CreateDevice1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, TEZHIP_D3D10_CREATE_DEVICE_PRIVATE, D3D10_FEATURE_LEVEL_10_1,
        D3D10_1_SDK_VERSION, NULL) == E_INVALIDARG);
    EXPECT(D3D10CreateDevice1(NULL, (D3D10_DRIVER_TYPE)0xffffffff, NULL, TEZHIP_D3D10_CREATE_DEVICE_PRIVATE, D3D10_FEATURE_LEVEL_10_1,
        D3D10_1_SDK_VERSION, &d) == E_INVALIDARG && !d);
    EXPECT(D3D10CreateDevice(NULL, D3D10_DRIVER_TYPE_REFERENCE, NULL, TEZHIP_D3D10_CREATE_DEVICE_PRIVATE, D3D10_SDK_VERSION, &device)
           == DXGI_ERROR_UNSUPPORTED && !device);
    /* 9_x levels are real, the private flag or not. */
    EXPECT(D3D10CreateDevice1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, TEZHIP_D3D10_CREATE_DEVICE_PRIVATE, D3D10_FEATURE_LEVEL_9_3,
        D3D10_1_SDK_VERSION, &d) == S_OK && d->lpVtbl->GetFeatureLevel(d) == D3D10_FEATURE_LEVEL_9_3);
    EXPECT(d->lpVtbl->Release(d) == 0);
    DXGI_SWAP_CHAIN_DESC swapchain_desc;
    memset(&swapchain_desc, 0, sizeof(swapchain_desc));
    IDXGISwapChain *swapchain = (IDXGISwapChain *)1;
    EXPECT(D3D10CreateDeviceAndSwapChain1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, TEZHIP_D3D10_CREATE_DEVICE_PRIVATE,
        D3D10_FEATURE_LEVEL_10_1, D3D10_1_SDK_VERSION, &swapchain_desc, &swapchain, NULL) == E_INVALIDARG && !swapchain);
    EXPECT(D3D10CreateDeviceAndSwapChain1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, TEZHIP_D3D10_CREATE_DEVICE_PRIVATE,
        D3D10_FEATURE_LEVEL_10_0, D3D10_1_SDK_VERSION, NULL, NULL, &d) == S_OK && d);
    /* 10_0 for real on Metal and Linux's drivers, the private flag ignored; the private level standing for it on MoltenVK. */
    const char *route = getenv("TEZHIP_D3D11_TARGET");
    const int metal = !route || strcmp(route, "vulkan") != 0;
#if defined(__linux__) || defined(HOST_LINUX)
    const int ten = 1;    /* drivers with geometry stages, stream output and null descriptors */
#else
    const int ten = metal;
#endif
    (void)metal;
    EXPECT(d->lpVtbl->GetFeatureLevel(d) == (ten ? D3D10_FEATURE_LEVEL_10_0 : TEZHIP_D3D10_FEATURE_LEVEL_PRIVATE));
    EXPECT(d->lpVtbl->Release(d) == 0);

    /* The factory of a device made without an adapter: DXGI 1.0's. A D3D11 device's is not. */
    device = make_device(0, 0);
    EXPECT(device);
    IDXGIDevice *dxgi = NULL;
    IDXGIAdapter *adapter = NULL;
    void *factory = NULL;
    EXPECT(device->lpVtbl->QueryInterface(device, &IID_IDXGIDevice, (void **)&dxgi) == S_OK);
    EXPECT(dxgi->lpVtbl->GetAdapter(dxgi, &adapter) == S_OK);
    EXPECT(adapter->lpVtbl->GetParent(adapter, &IID_IDXGIFactory, &factory) == S_OK && factory);
    ((IUnknown *)factory)->lpVtbl->Release((IUnknown *)factory);
    factory = NULL;
    EXPECT(adapter->lpVtbl->GetParent(adapter, &IID_IDXGIFactory1, &factory) == E_NOINTERFACE && !factory);
    adapter->lpVtbl->Release(adapter);
    dxgi->lpVtbl->Release(dxgi);
    ID3D11Device *plain = NULL;
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &plain, NULL, NULL) == S_OK);
    EXPECT(plain->lpVtbl->QueryInterface(plain, &IID_IDXGIDevice, (void **)&dxgi) == S_OK);
    EXPECT(dxgi->lpVtbl->GetAdapter(dxgi, &adapter) == S_OK);
    EXPECT(adapter->lpVtbl->GetParent(adapter, &IID_IDXGIFactory1, &factory) == S_OK && factory);
    ((IUnknown *)factory)->lpVtbl->Release((IUnknown *)factory);
    adapter->lpVtbl->Release(adapter);
    dxgi->lpVtbl->Release(dxgi);
    EXPECT(plain->lpVtbl->Release(plain) == 0);

    /* Debug interfaces: a debug device's, counted as the device. */
    void *none = NULL;
    EXPECT(device->lpVtbl->QueryInterface(device, &IID_ID3D10Debug, &none) == E_NOINTERFACE);
    EXPECT(device->lpVtbl->QueryInterface(device, &IID_ID3D10InfoQueue, &none) == E_NOINTERFACE);
    EXPECT(device->lpVtbl->QueryInterface(device, &IID_ID3D10SwitchToRef, &none) == E_NOINTERFACE);
    EXPECT(device->lpVtbl->Release(device) == 0);
    device = make_device(1, D3D10_CREATE_DEVICE_DEBUG);
    EXPECT(device);
    ULONG before = refs((IUnknown *)device);
    ID3D10Debug *debug = NULL;
    EXPECT(device->lpVtbl->QueryInterface(device, &IID_ID3D10Debug, (void **)&debug) == S_OK);
    EXPECT(refs((IUnknown *)device) == before + 1);
    EXPECT(debug->lpVtbl->SetFeatureMask(debug, D3D10_DEBUG_FEATURE_FLUSH_PER_RENDER_OP) == S_OK);
    EXPECT(debug->lpVtbl->GetFeatureMask(debug) == D3D10_DEBUG_FEATURE_FLUSH_PER_RENDER_OP);
    EXPECT(debug->lpVtbl->SetPresentPerRenderOpDelay(debug, 5) == S_OK && debug->lpVtbl->GetPresentPerRenderOpDelay(debug) == 5);
    EXPECT(debug->lpVtbl->Validate(debug) == S_OK);
    ID3D10Device *same = NULL;
    EXPECT(debug->lpVtbl->QueryInterface(debug, &IID_ID3D10Device, (void **)&same) == S_OK && same == device);
    same->lpVtbl->Release(same);
    debug->lpVtbl->Release(debug);
    ID3D10InfoQueue *queue = NULL;
    EXPECT(device->lpVtbl->QueryInterface(device, &IID_ID3D10InfoQueue, (void **)&queue) == S_OK);
    EXPECT(queue->lpVtbl->GetNumStoredMessages(queue) == 0);
    EXPECT(queue->lpVtbl->SetMessageCountLimit(queue, 7) == S_OK && queue->lpVtbl->GetMessageCountLimit(queue) == 7);
    queue->lpVtbl->Release(queue);
    ID3D10SwitchToRef *reference = NULL;
    EXPECT(device->lpVtbl->QueryInterface(device, &IID_ID3D10SwitchToRef, (void **)&reference) == S_OK);
    EXPECT(!reference->lpVtbl->SetUseRef(reference, 1) && !reference->lpVtbl->GetUseRef(reference));
    reference->lpVtbl->Release(reference);
    EXPECT(refs((IUnknown *)device) == before);

    /* Blend: independent only where the targets differ. */
    D3D10_BLEND_DESC blend_desc;
    memset(&blend_desc, 0, sizeof(blend_desc));
    blend_desc.SrcBlend = blend_desc.SrcBlendAlpha = D3D10_BLEND_ONE;
    blend_desc.DestBlend = blend_desc.DestBlendAlpha = D3D10_BLEND_ZERO;
    blend_desc.BlendOp = blend_desc.BlendOpAlpha = D3D10_BLEND_OP_ADD;
    for (int i = 0; i < 8; ++i) blend_desc.RenderTargetWriteMask[i] = D3D10_COLOR_WRITE_ENABLE_ALL;
    ID3D10BlendState *blend = NULL;
    ID3D11BlendState *blend11 = NULL;
    D3D11_BLEND_DESC blend11_desc;
    EXPECT(device->lpVtbl->CreateBlendState(device, &blend_desc, &blend) == S_OK);
    EXPECT(blend->lpVtbl->QueryInterface(blend, &IID_ID3D11BlendState, (void **)&blend11) == S_OK);
    blend11->lpVtbl->GetDesc(blend11, &blend11_desc);
    EXPECT(!blend11_desc.IndependentBlendEnable && !blend11_desc.RenderTarget[3].BlendEnable);
    blend11->lpVtbl->Release(blend11);
    blend->lpVtbl->Release(blend);
    blend_desc.BlendEnable[0] = 1;
    EXPECT(device->lpVtbl->CreateBlendState(device, &blend_desc, &blend) == S_OK);
    EXPECT(blend->lpVtbl->QueryInterface(blend, &IID_ID3D11BlendState, (void **)&blend11) == S_OK);
    blend11->lpVtbl->GetDesc(blend11, &blend11_desc);
    EXPECT(blend11_desc.IndependentBlendEnable && blend11_desc.RenderTarget[0].BlendEnable && !blend11_desc.RenderTarget[1].BlendEnable);
    blend11->lpVtbl->Release(blend11);
    blend->lpVtbl->Release(blend);
    EXPECT(device->lpVtbl->Release(device) == 0);

    if (level_rules(0) || level_rules(1)) return 1;
    printf("d3d10 rules: passed\n");
    return 0;
}
