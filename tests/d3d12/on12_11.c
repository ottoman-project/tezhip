/* The D3D11 side of tests/d3d12/on12.c, in a translation unit of its own (tezhip/d3d11on12.h, with D3D12's types opaque). */
#include <tezhip/d3d11on12.h>
#include <string.h>

static ID3D11Device *device;
static ID3D11DeviceContext *context;
static ID3D11On12Device2 *on12;

/* D3D11On12CreateDevice over a D3D12 device and queue; 0 when refused. */
int o11_create(void *device12, void *queue12) {
    IUnknown *queues[] = {(IUnknown *)queue12};
    D3D_FEATURE_LEVEL level = 0;
    if (D3D11On12CreateDevice((IUnknown *)device12, 0, NULL, 0, queues, 1, 0, &device, &context, &level) != S_OK) return 0;
    return device->lpVtbl->QueryInterface(device, &IID_ID3D11On12Device2, (void **)&on12) == S_OK && level != 0;
}
/* Whether a device D3D11CreateDevice made answers ID3D11On12Device (it must not). */
int o11_plain_answers(void) {
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *plain = NULL;
    void *face = NULL;
    if (D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &plain, NULL, NULL) != S_OK) return 1;
    HRESULT hr = plain->lpVtbl->QueryInterface(plain, &IID_ID3D11On12Device, &face);
    plain->lpVtbl->Release(plain);
    return hr == S_OK;
}
/* GetD3D12Device, as the IID given. */
void *o11_device12(const void *iid) {
    void *out = NULL;
    return on12->lpVtbl->GetD3D12Device(on12, iid, &out) == S_OK ? out : NULL;
}
/* CreateWrappedResource with bind flags `bind`; the HRESULT, the resource in `out`. */
long o11_wrap(void *resource12, unsigned bind, int buffer, void **out) {
    D3D11_RESOURCE_FLAGS flags = {bind, 0, 0, 0};
    return on12->lpVtbl->CreateWrappedResource(on12, (IUnknown *)resource12, &flags, 0x4, 0, buffer ? &IID_ID3D11Buffer : &IID_ID3D11Texture2D, out);
}
unsigned o11_texture_bind(void *texture) {
    D3D11_TEXTURE2D_DESC desc;
    ((ID3D11Texture2D *)texture)->lpVtbl->GetDesc(texture, &desc);
    return desc.Width == 64 ? desc.BindFlags : 0;
}
void o11_acquire(void *resource) {
    ID3D11Resource *r = resource;
    on12->lpVtbl->AcquireWrappedResources(on12, &r, 1);
}
void o11_release_wrapped(void *resource) {
    ID3D11Resource *r = resource;
    on12->lpVtbl->ReleaseWrappedResources(on12, &r, 1);
}
int o11_clear(void *texture, const float color[4]) {
    ID3D11RenderTargetView *rtv = NULL;
    if (device->lpVtbl->CreateRenderTargetView(device, (ID3D11Resource *)texture, NULL, &rtv) != S_OK) return 0;
    context->lpVtbl->ClearRenderTargetView(context, rtv, color);
    rtv->lpVtbl->Release(rtv);
    return 1;
}
int o11_read_texture(void *texture, unsigned side, unsigned *out) {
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
/* Resolves a 4-sample texture of `format`'s family and reads it; then clears it to `color` through a view in `format`. */
int o11_resolve_clear(void *texture, DXGI_FORMAT format, unsigned side, unsigned *out, const float color[4]) {
    D3D11_TEXTURE2D_DESC desc = {.Width = side, .Height = side, .MipLevels = 1, .ArraySize = 1, .Format = format, .SampleDesc = {1, 0},
                                 .BindFlags = D3D11_BIND_RENDER_TARGET};
    ID3D11Texture2D *single = NULL;
    if (device->lpVtbl->CreateTexture2D(device, &desc, NULL, &single) != S_OK) return 0;
    context->lpVtbl->ResolveSubresource(context, (ID3D11Resource *)single, 0, (ID3D11Resource *)texture, 0, format);
    int done = o11_read_texture(single, side, out);
    single->lpVtbl->Release(single);
    D3D11_RENDER_TARGET_VIEW_DESC vd = {.Format = format, .ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS};
    ID3D11RenderTargetView *rtv = NULL;
    if (device->lpVtbl->CreateRenderTargetView(device, (ID3D11Resource *)texture, &vd, &rtv) != S_OK) return 0;
    context->lpVtbl->ClearRenderTargetView(context, rtv, color);
    rtv->lpVtbl->Release(rtv);
    return done;
}
int o11_read_buffer(void *buffer, unsigned bytes, void *out) {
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
/* UnwrapUnderlyingResource, as the IID given. */
void *o11_unwrap(void *resource, void *queue12, const void *iid) {
    void *out = NULL;
    return on12->lpVtbl->UnwrapUnderlyingResource(on12, resource, queue12, iid, &out) == S_OK ? out : NULL;
}
long o11_return(void *resource, unsigned long long value, void *fence12) {
    UINT64 v = value;
    ID3D12Fence *f = fence12;
    return on12->lpVtbl->ReturnUnderlyingResource(on12, resource, 1, &v, &f);
}
unsigned long o11_release_object(void *object) { return ((IUnknown *)object)->lpVtbl->Release(object); }
void o11_flush(void) { context->lpVtbl->Flush(context); }
unsigned long o11_close(void) {
    on12->lpVtbl->Release(on12);
    context->lpVtbl->Release(context);
    return device->lpVtbl->Release(device);
}
