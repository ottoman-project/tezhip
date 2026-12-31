/* The Direct3D 10 device (src/d3d11/d3d10_device.yugo), through libtezhip_d3d10's entry points:
 * - creation: Tezhip's private level (D3D10CreateDevice1 at
 *   TEZHIP_D3D10_FEATURE_LEVEL_PRIVATE, D3D10CreateDevice with TEZHIP_D3D10_CREATE_DEVICE_PRIVATE), the SDK
 *   versions, driver types and flags refused as Windows refuses them;
 * - interfaces: ID3D10Device1, ID3D11Device both ways, IDXGIDevice, ID3D10Multithread counted as the device and
 *   protected unless single-threaded (sharing the immediate context's ID3D11Multithread flag); a device
 *   D3D11CreateDevice made answers ID3D10Multithread alone;
 * - its objects' GetDevice answers it;
 * - a triangle drawn through Direct3D 10 calls alone (a vertex buffer, an input layout, a constant buffer,
 *   shaders, a viewport, a render target) and read back through a staging texture's Map;
 * - getters answering Direct3D 10's objects, viewports as integers, ClearState unbinding them;
 * - an event query; a swap chain over a layer, its back buffer an ID3D10Texture2D, presented. */
#include <tezhip/d3d10.h>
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

void *layer_metal(double width, double height);
void layer_release(void *layer);

static const char *directory = "tests/d3d11";
static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/geometry.%s.dxbc", directory, name);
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

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];

    /* Creation. */
    ID3D10Device *device = NULL;
    ID3D10Device1 *d = NULL;
    /* 10_0 and 10_1 for real on Metal and Linux's drivers, unsupported on MoltenVK without the private flag. */
    const char *route = getenv("TEZHIP_D3D11_TARGET");
    const int metal = !route || strcmp(route, "vulkan") != 0;
#if defined(__linux__) || defined(HOST_LINUX)
    const int ten = 1;    /* drivers with geometry stages, stream output and null descriptors */
#else
    const int ten = metal;
#endif
    (void)metal;
    HRESULT made = D3D10CreateDevice(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, 0, D3D10_SDK_VERSION, &device);
    EXPECT(ten ? made == S_OK && device : made == DXGI_ERROR_UNSUPPORTED && !device);
    if (device) {
        ID3D10Device1 *one = NULL;
        EXPECT(device->lpVtbl->QueryInterface(device, &IID_ID3D10Device1, (void **)&one) == S_OK &&
               one->lpVtbl->GetFeatureLevel(one) == D3D10_FEATURE_LEVEL_10_0);
        one->lpVtbl->Release(one);
        EXPECT(device->lpVtbl->Release(device) == 0);
        device = NULL;
    }
    EXPECT(D3D10CreateDevice(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, TEZHIP_D3D10_CREATE_DEVICE_PRIVATE, D3D10_SDK_VERSION + 1, &device)
           == E_INVALIDARG);
    EXPECT(D3D10CreateDevice(NULL, D3D10_DRIVER_TYPE_WARP, NULL, TEZHIP_D3D10_CREATE_DEVICE_PRIVATE, D3D10_SDK_VERSION, &device)
           == DXGI_ERROR_UNSUPPORTED);
    made = D3D10CreateDevice1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, 0, D3D10_FEATURE_LEVEL_10_1, D3D10_1_SDK_VERSION, &d);
    EXPECT(ten ? made == S_OK && d && d->lpVtbl->GetFeatureLevel(d) == D3D10_FEATURE_LEVEL_10_1 : made == DXGI_ERROR_UNSUPPORTED && !d);
    if (d) {
        EXPECT(d->lpVtbl->Release(d) == 0);
        d = NULL;
    }
    EXPECT(D3D10CreateDevice1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, 0, (D3D10_FEATURE_LEVEL1)0x1234, D3D10_1_SDK_VERSION, &d) == E_INVALIDARG);
    EXPECT(D3D10CreateDevice1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, 0, TEZHIP_D3D10_FEATURE_LEVEL_PRIVATE, D3D10_SDK_VERSION, &d)
           == E_INVALIDARG);
    EXPECT(D3D10CreateDevice1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, D3D10_CREATE_DEVICE_SWITCH_TO_REF, TEZHIP_D3D10_FEATURE_LEVEL_PRIVATE,
        D3D10_1_SDK_VERSION, &d) == DXGI_ERROR_UNSUPPORTED);
    EXPECT(D3D10CreateDevice(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, TEZHIP_D3D10_CREATE_DEVICE_PRIVATE | D3D10_CREATE_DEVICE_SINGLETHREADED,
        D3D10_SDK_VERSION, &device) == S_OK && device);
    EXPECT(device->lpVtbl->GetCreationFlags(device) == D3D10_CREATE_DEVICE_SINGLETHREADED);
    ID3D10Multithread *multithread = NULL;
    EXPECT(device->lpVtbl->QueryInterface(device, &IID_ID3D10Multithread, (void **)&multithread) == S_OK);
    EXPECT(!multithread->lpVtbl->GetMultithreadProtected(multithread));
    multithread->lpVtbl->Release(multithread);
    EXPECT(device->lpVtbl->Release(device) == 0);

    EXPECT(D3D10CreateDevice1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, 0, TEZHIP_D3D10_FEATURE_LEVEL_PRIVATE, D3D10_1_SDK_VERSION, &d) == S_OK);
    EXPECT(d->lpVtbl->GetFeatureLevel(d) == TEZHIP_D3D10_FEATURE_LEVEL_PRIVATE && d->lpVtbl->GetCreationFlags(d) == 0);

    /* Interfaces. */
    ID3D10Device *d10 = NULL;
    ID3D11Device *d11 = NULL;
    IDXGIDevice *dxgi = NULL;
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_ID3D10Device, (void **)&d10) == S_OK && (void *)d10 == (void *)d);
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_ID3D11Device, (void **)&d11) == S_OK && d11 && (void *)d11 != (void *)d);
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_IDXGIDevice, (void **)&dxgi) == S_OK);
    ID3D10Device1 *again = NULL;
    EXPECT(d11->lpVtbl->QueryInterface(d11, &IID_ID3D10Device1, (void **)&again) == S_OK && again == d);
    again->lpVtbl->Release(again);
    ULONG before = refs((IUnknown *)d);
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_ID3D10Multithread, (void **)&multithread) == S_OK);
    EXPECT(refs((IUnknown *)d) == before + 1 && refs((IUnknown *)multithread) == before + 1);
    EXPECT(multithread->lpVtbl->GetMultithreadProtected(multithread));
    ID3D11DeviceContext *immediate = NULL;
    ID3D11Multithread *multithread11 = NULL;
    d11->lpVtbl->GetImmediateContext(d11, &immediate);
    EXPECT(immediate->lpVtbl->QueryInterface(immediate, &IID_ID3D11Multithread, (void **)&multithread11) == S_OK);
    EXPECT(multithread11->lpVtbl->GetMultithreadProtected(multithread11));
    EXPECT(multithread->lpVtbl->SetMultithreadProtected(multithread, 0) && !multithread11->lpVtbl->GetMultithreadProtected(multithread11));
    multithread->lpVtbl->SetMultithreadProtected(multithread, 1);
    multithread11->lpVtbl->Release(multithread11);
    immediate->lpVtbl->Release(immediate);
    multithread->lpVtbl->Release(multithread);
    dxgi->lpVtbl->Release(dxgi);
    d10->lpVtbl->Release(d10);

    ID3D11Device *plain = NULL;
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &plain, NULL, NULL) == S_OK);
    void *none = NULL;
    EXPECT(plain->lpVtbl->QueryInterface(plain, &IID_ID3D10Device, &none) == E_NOINTERFACE);
    /* ID3D10Multithread answers on every device (Wine's d3d11 tests, test_device_interfaces). */
    EXPECT(plain->lpVtbl->QueryInterface(plain, &IID_ID3D10Multithread, &none) == S_OK && none);
    ((IUnknown *)none)->lpVtbl->Release((IUnknown *)none);
    plain->lpVtbl->Release(plain);

    /* A render target, a staging copy and a triangle drawn into the target through Direct3D 10 calls. */
    D3D10_TEXTURE2D_DESC td = {.Width = 4, .Height = 4, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
        .SampleDesc = {1, 0}, .Usage = D3D10_USAGE_DEFAULT, .BindFlags = D3D10_BIND_RENDER_TARGET};
    ID3D10Texture2D *target = NULL, *staging = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target) == S_OK && target);
    ID3D10Device *owner = NULL;
    target->lpVtbl->GetDevice(target, &owner);
    EXPECT((void *)owner == (void *)d);
    owner->lpVtbl->Release(owner);
    td.Usage = D3D10_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D10_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging) == S_OK);
    ID3D10RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D10Resource *)target, NULL, &rtv) == S_OK);

    size_t vs_size = 0, ps_size = 0;
    void *vs_code = load("vs_main", &vs_size), *ps_code = load("ps_plain", &ps_size);
    EXPECT(vs_code && ps_code);
    ID3D10VertexShader *vs = NULL;
    ID3D10PixelShader *ps = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs_code, vs_size, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, ps_code, ps_size, &ps) == S_OK);
    D3D10_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D10_INPUT_PER_VERTEX_DATA, 0};
    ID3D10InputLayout *layout = NULL;
    EXPECT(d->lpVtbl->CreateInputLayout(d, &element, 1, vs_code, vs_size, &layout) == S_OK);
    static const float corners[6] = {-1.0f, -1.0f, -1.0f, 3.0f, 3.0f, -1.0f};
    static const float shift[4] = {0.0f, 0.0f, 1.0f, 0.5f};
    D3D10_BUFFER_DESC vd = {.ByteWidth = sizeof(corners), .Usage = D3D10_USAGE_IMMUTABLE, .BindFlags = D3D10_BIND_VERTEX_BUFFER};
    D3D10_SUBRESOURCE_DATA vdata = {corners, 0, 0};
    D3D10_BUFFER_DESC cd = {.ByteWidth = sizeof(shift), .Usage = D3D10_USAGE_IMMUTABLE, .BindFlags = D3D10_BIND_CONSTANT_BUFFER};
    D3D10_SUBRESOURCE_DATA cdata = {shift, 0, 0};
    ID3D10Buffer *vb = NULL, *cb = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &vd, &vdata, &vb) == S_OK);
    EXPECT(d->lpVtbl->CreateBuffer(d, &cd, &cdata, &cb) == S_OK);

    const float blue[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    d->lpVtbl->ClearRenderTargetView(d, rtv, blue);
    d->lpVtbl->OMSetRenderTargets(d, 1, &rtv, NULL);
    D3D10_VIEWPORT viewport = {0, 0, 4, 4, 0.0f, 1.0f};
    d->lpVtbl->RSSetViewports(d, 1, &viewport);
    UINT stride = 8, offset = 0;
    d->lpVtbl->IASetVertexBuffers(d, 0, 1, &vb, &stride, &offset);
    d->lpVtbl->IASetInputLayout(d, layout);
    d->lpVtbl->IASetPrimitiveTopology(d, D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    d->lpVtbl->VSSetShader(d, vs);
    d->lpVtbl->VSSetConstantBuffers(d, 0, 1, &cb);
    d->lpVtbl->PSSetShader(d, ps);
    d->lpVtbl->Draw(d, 3, 0);
    d->lpVtbl->CopyResource(d, (ID3D10Resource *)staging, (ID3D10Resource *)target);
    D3D10_MAPPED_TEXTURE2D mapped;
    EXPECT(staging->lpVtbl->Map(staging, 0, D3D10_MAP_READ, 0, &mapped) == S_OK && mapped.pData);
    for (int y = 0; y < 4; ++y) {
        const unsigned char *row = (const unsigned char *)mapped.pData + y * mapped.RowPitch;
        for (int x = 0; x < 4; ++x) {
            const unsigned char *p = row + 4 * x;
            if (!(p[0] == 255 && p[1] >= 127 && p[1] <= 128 && p[2] == 0 && p[3] == 255)) {
                fprintf(stderr, "pixel (%d, %d): (%u, %u, %u, %u)\n", x, y, p[0], p[1], p[2], p[3]);
                return 1;
            }
        }
    }
    staging->lpVtbl->Unmap(staging, 0);

    /* Getters answer Direct3D 10's objects; viewports as integers. */
    ID3D10VertexShader *vs_bound = NULL;
    ID3D10Buffer *cb_bound = NULL, *vb_bound = NULL;
    ID3D10RenderTargetView *rtv_bound = NULL;
    ID3D10DepthStencilView *dsv_bound = (ID3D10DepthStencilView *)(uintptr_t)1;
    ID3D10InputLayout *layout_bound = NULL;
    d->lpVtbl->VSGetShader(d, &vs_bound);
    d->lpVtbl->VSGetConstantBuffers(d, 0, 1, &cb_bound);
    d->lpVtbl->OMGetRenderTargets(d, 1, &rtv_bound, &dsv_bound);
    d->lpVtbl->IAGetInputLayout(d, &layout_bound);
    UINT stride_bound = 0, offset_bound = 1;
    d->lpVtbl->IAGetVertexBuffers(d, 0, 1, &vb_bound, &stride_bound, &offset_bound);
    EXPECT(vs_bound == vs && cb_bound == cb && rtv_bound == rtv && !dsv_bound && layout_bound == layout && vb_bound == vb &&
           stride_bound == 8 && offset_bound == 0);
    vs_bound->lpVtbl->Release(vs_bound);
    cb_bound->lpVtbl->Release(cb_bound);
    rtv_bound->lpVtbl->Release(rtv_bound);
    layout_bound->lpVtbl->Release(layout_bound);
    vb_bound->lpVtbl->Release(vb_bound);
    D3D10_VIEWPORT viewports[2];
    UINT count = 2;
    d->lpVtbl->RSGetViewports(d, &count, viewports);
    EXPECT(count == 1 && viewports[0].Width == 4 && viewports[0].Height == 4 && viewports[0].TopLeftX == 0 && viewports[0].MaxDepth == 1.0f);
    D3D10_PRIMITIVE_TOPOLOGY topology = 0;
    d->lpVtbl->IAGetPrimitiveTopology(d, &topology);
    EXPECT(topology == D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    d->lpVtbl->ClearState(d);
    d->lpVtbl->VSGetShader(d, &vs_bound);
    d->lpVtbl->OMGetRenderTargets(d, 1, &rtv_bound, NULL);
    EXPECT(!vs_bound && !rtv_bound);

    D3D10_QUERY_DESC qd = {D3D10_QUERY_EVENT, 0};
    ID3D10Query *query = NULL;
    EXPECT(d->lpVtbl->CreateQuery(d, &qd, &query) == S_OK);
    qd.Query = (D3D10_QUERY)8; /* D3D11_QUERY_SO_STATISTICS_STREAM0 */
    ID3D10Query *refused = NULL;
    EXPECT(d->lpVtbl->CreateQuery(d, &qd, &refused) == E_INVALIDARG && !refused);
    query->lpVtbl->End(query);
    BOOL done = 0;
    HRESULT hr;
    hr = wait_data((ID3D10Asynchronous *)query, &done, sizeof(done));
    EXPECT(hr == S_OK && done);
    query->lpVtbl->Release(query);

    /* Text filter size and exception mode are kept. */
    UINT width = 0, height = 0;
    d->lpVtbl->SetTextFilterSize(d, 3, 5);
    d->lpVtbl->GetTextFilterSize(d, &width, &height);
    EXPECT(width == 3 && height == 5);
    EXPECT(d->lpVtbl->SetExceptionMode(d, D3D10_RAISE_FLAG_DRIVER_INTERNAL_ERROR) == S_OK &&
           d->lpVtbl->GetExceptionMode(d) == D3D10_RAISE_FLAG_DRIVER_INTERNAL_ERROR);
    EXPECT(d->lpVtbl->SetExceptionMode(d, 2) == E_INVALIDARG);

    layout->lpVtbl->Release(layout);
    vs->lpVtbl->Release(vs);
    ps->lpVtbl->Release(ps);
    vb->lpVtbl->Release(vb);
    cb->lpVtbl->Release(cb);
    rtv->lpVtbl->Release(rtv);
    staging->lpVtbl->Release(staging);
    target->lpVtbl->Release(target);
    d11->lpVtbl->Release(d11);
    EXPECT(d->lpVtbl->Release(d) == 0);
    free(vs_code);
    free(ps_code);

    /* A swap chain over a layer: its back buffer an ID3D10Texture2D, cleared and presented. */
    void *layer = layer_metal(8, 4);
    HWND window = NULL;
    EXPECT(tezhip_d3d11_window_from_layer(layer, &window) == S_OK && window);
    DXGI_SWAP_CHAIN_DESC sd = {.BufferDesc = {8, 4, {60, 1}, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0}, .SampleDesc = {1, 0},
        .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 2, .OutputWindow = window, .Windowed = 1,
        .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD};
    IDXGISwapChain *swapchain = NULL;
    EXPECT(D3D10CreateDeviceAndSwapChain1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, 0, TEZHIP_D3D10_FEATURE_LEVEL_PRIVATE, D3D10_1_SDK_VERSION,
        &sd, &swapchain, &d) == S_OK && swapchain && d);
    ID3D10Texture2D *back = NULL;
    EXPECT(swapchain->lpVtbl->GetBuffer(swapchain, 0, &IID_ID3D10Texture2D, (void **)&back) == S_OK && back);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D10Resource *)back, NULL, &rtv) == S_OK);
    d->lpVtbl->ClearRenderTargetView(d, rtv, blue);
    EXPECT(swapchain->lpVtbl->Present(swapchain, 0, 0) == S_OK);
    ID3D10Device *swap_device = NULL;
    EXPECT(swapchain->lpVtbl->GetDevice(swapchain, &IID_ID3D10Device, (void **)&swap_device) == S_OK && (void *)swap_device == (void *)d);
    swap_device->lpVtbl->Release(swap_device);
    rtv->lpVtbl->Release(rtv);
    back->lpVtbl->Release(back);
    swapchain->lpVtbl->Release(swapchain);
    EXPECT(d->lpVtbl->Release(d) == 0);
    tezhip_d3d11_window_release(window);
    layer_release(layer);
    printf("d3d10 device: ok\n");
    return 0;
}
