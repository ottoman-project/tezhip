/* A SEQUENTIAL swap chain's further buffers: three 8 x 4 buffers;
 * each Present shows buffer 0 and rotates the contents as DXGI does (buffer 1's become buffer 0's, buffer 0's the last's),
 * the texture objects and their views staying put:
 * - red cleared into buffer 0 and presented (the layer shows red), green next (the layer shows green), blue last:
 *   buffer 0 reads blue, buffer 1 red, buffer 2 green;
 * - buffers past 0 take no render target view (E_INVALIDARG), and buffer 3 is past the count;
 * - a DISCARD chain's buffer 1 is DXGI_ERROR_INVALID_CALL;
 * - ResizeBuffers is refused while the program holds buffer 1, and after its release the buffers come back at the new
 *   size. */
#include <tezhip/d3d11.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

void *layer_metal(double width, double height);
void layer_release(void *layer);
int layer_presented(void *layer, uint8_t *out, uint32_t width, uint32_t height);

static ID3D11Device *d;
static ID3D11DeviceContext *ctx;

/* Buffer `texture`'s first texel, as B8G8R8A8 bytes in a word. */
static int texel(ID3D11Texture2D *texture, unsigned *out) {
    D3D11_TEXTURE2D_DESC td;
    texture->lpVtbl->GetDesc(texture, &td);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    td.MiscFlags = 0;
    ID3D11Texture2D *staging = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging) == S_OK);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)texture);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    *out = *(const unsigned *)mapped.pData;
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    staging->lpVtbl->Release(staging);
    return 0;
}

static int presented(void *layer, unsigned expected) {
    uint8_t pixels[4 * 8 * 4];
    EXPECT(layer_presented(layer, pixels, 8, 4) == 0);
    unsigned got;
    memcpy(&got, pixels, 4);
    if (got != expected) { fprintf(stderr, "presented 0x%08x, expected 0x%08x\n", got, expected); return 1; }
    return 0;
}

int main(void) {
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    IDXGIFactory1 *factory = NULL;
    EXPECT(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory) == S_OK);
    void *layer = layer_metal(8, 4);
    HWND window = NULL;
    EXPECT(tezhip_d3d11_window_from_layer(layer, &window) == S_OK);
    DXGI_SWAP_CHAIN_DESC sd = {.BufferDesc = {.Width = 8, .Height = 4, .Format = DXGI_FORMAT_B8G8R8A8_UNORM}, .SampleDesc = {1, 0},
                               .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT | DXGI_USAGE_SHADER_INPUT, .BufferCount = 3,
                               .OutputWindow = window, .Windowed = 1, .SwapEffect = DXGI_SWAP_EFFECT_SEQUENTIAL};
    IDXGISwapChain *swapchain = NULL;
    EXPECT(factory->lpVtbl->CreateSwapChain(factory, (IUnknown *)d, &sd, &swapchain) == S_OK);
    ID3D11Texture2D *buffers[3] = {NULL, NULL, NULL}, *past = NULL;
    for (UINT i = 0; i < 3; ++i) EXPECT(swapchain->lpVtbl->GetBuffer(swapchain, i, &IID_ID3D11Texture2D, (void **)&buffers[i]) == S_OK);
    EXPECT(buffers[0] != buffers[1] && buffers[1] != buffers[2]);
    EXPECT(swapchain->lpVtbl->GetBuffer(swapchain, 3, &IID_ID3D11Texture2D, (void **)&past) == DXGI_ERROR_INVALID_CALL && !past);
    ID3D11RenderTargetView *rtv = NULL, *refused = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)buffers[0], NULL, &rtv) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)buffers[1], NULL, &refused) == E_INVALIDARG && !refused);
    ID3D11ShaderResourceView *srv = NULL;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)buffers[1], NULL, &srv) == S_OK);
    srv->lpVtbl->Release(srv);

    const float red[4] = {1, 0, 0, 1}, green[4] = {0, 1, 0, 1}, blue[4] = {0, 0, 1, 1};
    const unsigned red_bgra = 0xffff0000u, green_bgra = 0xff00ff00u, blue_bgra = 0xff0000ffu;
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, red);
    EXPECT(swapchain->lpVtbl->Present(swapchain, 0, 0) == S_OK);
    ctx->lpVtbl->Flush(ctx);
    unsigned got = 0;
    if (texel(buffers[2], &got)) return 1;
    EXPECT(got == red_bgra);
    if (presented(layer, red_bgra)) return 1;
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, green);
    EXPECT(swapchain->lpVtbl->Present(swapchain, 0, 0) == S_OK);
    if (texel(buffers[2], &got)) return 1;
    EXPECT(got == green_bgra);
    if (presented(layer, green_bgra)) return 1;
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, blue);
    unsigned expected[3] = {blue_bgra, red_bgra, green_bgra};
    for (int i = 0; i < 3; ++i) {
        if (texel(buffers[i], &got)) return 1;
        if (got != expected[i]) { fprintf(stderr, "buffer %d: 0x%08x, expected 0x%08x\n", i, got, expected[i]); return 1; }
    }

    /* ResizeBuffers waits for the program's buffers. */
    rtv->lpVtbl->Release(rtv);
    buffers[0]->lpVtbl->Release(buffers[0]);
    buffers[2]->lpVtbl->Release(buffers[2]);
    EXPECT(swapchain->lpVtbl->ResizeBuffers(swapchain, 0, 16, 8, DXGI_FORMAT_UNKNOWN, 0) == DXGI_ERROR_INVALID_CALL);
    buffers[1]->lpVtbl->Release(buffers[1]);
    EXPECT(swapchain->lpVtbl->ResizeBuffers(swapchain, 0, 16, 8, DXGI_FORMAT_UNKNOWN, 0) == S_OK);
    EXPECT(swapchain->lpVtbl->GetBuffer(swapchain, 2, &IID_ID3D11Texture2D, (void **)&buffers[2]) == S_OK);
    D3D11_TEXTURE2D_DESC td;
    buffers[2]->lpVtbl->GetDesc(buffers[2], &td);
    EXPECT(td.Width == 16 && td.Height == 8);
    buffers[2]->lpVtbl->Release(buffers[2]);
    EXPECT(swapchain->lpVtbl->Release(swapchain) == 0);

    /* A DISCARD chain reads no buffer past 0. */
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    sd.BufferCount = 2;
    EXPECT(factory->lpVtbl->CreateSwapChain(factory, (IUnknown *)d, &sd, &swapchain) == S_OK);
    EXPECT(swapchain->lpVtbl->GetBuffer(swapchain, 1, &IID_ID3D11Texture2D, (void **)&past) == DXGI_ERROR_INVALID_CALL && !past);
    EXPECT(swapchain->lpVtbl->Release(swapchain) == 0);

    EXPECT(tezhip_d3d11_window_release(window) == S_OK);
    layer_release(layer);
    factory->lpVtbl->Release(factory);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("rotation: ok\n");
    return 0;
}
