/* The D3D11 side of tests/d3d12/shared_resources.c, in a translation unit of its own (as shared_fences11.c). */
#include <tezhip/d3d11.h>
#include <stdlib.h>
#include <string.h>

static ID3D11Device *device;
static ID3D11DeviceContext *context;

int r11_create(void) {
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    return D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &device, NULL, &context) == S_OK;
}
unsigned long r11_release(void) {
    context->lpVtbl->Release(context);
    return device->lpVtbl->Release(device);
}
void r11_flush(void) { context->lpVtbl->Flush(context); }

/* OpenSharedResource1 of a texture's NT handle: its object, with its width and format; NULL when refused. */
void *r11_open_texture(void *handle, unsigned *width, unsigned *format) {
    ID3D11Device1 *d1 = NULL;
    ID3D11Texture2D *t = NULL;
    if (device->lpVtbl->QueryInterface(device, &IID_ID3D11Device1, (void **)&d1) != S_OK) return NULL;
    HRESULT hr = d1->lpVtbl->OpenSharedResource1(d1, handle, &IID_ID3D11Texture2D, (void **)&t);
    d1->lpVtbl->Release(d1);
    if (hr != S_OK) return NULL;
    D3D11_TEXTURE2D_DESC desc;
    t->lpVtbl->GetDesc(t, &desc);
    *width = desc.Width;
    *format = desc.Format;
    return t;
}
void r11_release_object(void *object) { ((IUnknown *)object)->lpVtbl->Release(object); }

/* Clears a texture through a render target view. */
int r11_clear(void *texture, const float color[4]) {
    ID3D11RenderTargetView *rtv = NULL;
    if (device->lpVtbl->CreateRenderTargetView(device, (ID3D11Resource *)texture, NULL, &rtv) != S_OK) return 0;
    context->lpVtbl->ClearRenderTargetView(context, rtv, color);
    rtv->lpVtbl->Release(rtv);
    return 1;
}

/* A side x side RGBA8 texture read back into `out`. */
int r11_read(void *texture, unsigned side, unsigned *out) {
    D3D11_TEXTURE2D_DESC desc = {.Width = side, .Height = side, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                                 .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    ID3D11Texture2D *s = NULL;
    if (device->lpVtbl->CreateTexture2D(device, &desc, NULL, &s) != S_OK) return 0;
    context->lpVtbl->CopyResource(context, (ID3D11Resource *)s, (ID3D11Resource *)texture);
    D3D11_MAPPED_SUBRESOURCE m;
    if (context->lpVtbl->Map(context, (ID3D11Resource *)s, 0, D3D11_MAP_READ, 0, &m) != S_OK) return 0;
    for (unsigned y = 0; y < side; ++y) memcpy(out + y * side, (char *)m.pData + y * m.RowPitch, side * 4);
    context->lpVtbl->Unmap(context, (ID3D11Resource *)s, 0);
    s->lpVtbl->Release(s);
    return 1;
}

/* OpenSharedResource1 of a buffer's NT handle, with its size; NULL when refused. */
void *r11_open_buffer(void *handle, unsigned *bytes) {
    ID3D11Device1 *d1 = NULL;
    ID3D11Buffer *b = NULL;
    if (device->lpVtbl->QueryInterface(device, &IID_ID3D11Device1, (void **)&d1) != S_OK) return NULL;
    HRESULT hr = d1->lpVtbl->OpenSharedResource1(d1, handle, &IID_ID3D11Buffer, (void **)&b);
    d1->lpVtbl->Release(d1);
    if (hr != S_OK) return NULL;
    D3D11_BUFFER_DESC desc;
    b->lpVtbl->GetDesc(b, &desc);
    *bytes = desc.ByteWidth;
    return b;
}

/* A buffer's bytes, through a staging copy. */
int r11_read_buffer(void *buffer, unsigned bytes, void *out) {
    D3D11_BUFFER_DESC desc = {.ByteWidth = bytes, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    ID3D11Buffer *s = NULL;
    if (device->lpVtbl->CreateBuffer(device, &desc, NULL, &s) != S_OK) return 0;
    context->lpVtbl->CopyResource(context, (ID3D11Resource *)s, (ID3D11Resource *)buffer);
    D3D11_MAPPED_SUBRESOURCE m;
    if (context->lpVtbl->Map(context, (ID3D11Resource *)s, 0, D3D11_MAP_READ, 0, &m) != S_OK) return 0;
    memcpy(out, m.pData, bytes);
    context->lpVtbl->Unmap(context, (ID3D11Resource *)s, 0);
    s->lpVtbl->Release(s);
    return 1;
}

/* An update of a whole buffer (staged, for an opened one). */
void r11_update_buffer(void *buffer, const void *data) {
    context->lpVtbl->UpdateSubresource(context, (ID3D11Resource *)buffer, 0, NULL, data, 0, 0);
}

/* A shared (NT handle) DEFAULT buffer of `bytes` holding `data`, and its handle. */
void *r11_shared_buffer(unsigned bytes, const void *data, void **handle) {
    D3D11_BUFFER_DESC desc = {.ByteWidth = bytes, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE,
                              .MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE};
    D3D11_SUBRESOURCE_DATA initial = {data, 0, 0};
    ID3D11Buffer *b = NULL;
    IDXGIResource1 *r = NULL;
    if (device->lpVtbl->CreateBuffer(device, &desc, &initial, &b) != S_OK) return NULL;
    if (b->lpVtbl->QueryInterface(b, &IID_IDXGIResource1, (void **)&r) != S_OK) return NULL;
    HRESULT hr = r->lpVtbl->CreateSharedHandle(r, NULL, 0x80000000 | 1, NULL, handle);
    r->lpVtbl->Release(r);
    return hr == S_OK ? b : NULL;
}

/* A shared (NT handle) side x side RGBA8 render target cleared to `color`, flushed, and its handle. */
void *r11_shared_texture(unsigned side, const float color[4], void **handle) {
    D3D11_TEXTURE2D_DESC desc = {.Width = side, .Height = side, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                                 .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT,
                                 .BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
                                 .MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE};
    ID3D11Texture2D *t = NULL;
    IDXGIResource1 *r = NULL;
    if (device->lpVtbl->CreateTexture2D(device, &desc, NULL, &t) != S_OK) return NULL;
    if (t->lpVtbl->QueryInterface(t, &IID_IDXGIResource1, (void **)&r) != S_OK) return NULL;
    HRESULT hr = r->lpVtbl->CreateSharedHandle(r, NULL, 0x80000000 | 1, NULL, handle);
    r->lpVtbl->Release(r);
    if (hr != S_OK || !r11_clear(t, color)) return NULL;
    r11_flush();
    return t;
}
