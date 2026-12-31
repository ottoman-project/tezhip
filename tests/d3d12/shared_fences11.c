/* The D3D11 side of tests/d3d12/shared_fences.c, in a translation unit of its own (Tezhip's D3D11 header and the
 * DirectX-Headers D3D12 one do not share one): a device and its immediate context, its fences, GPU work, Signal and
 * Wait, as plain functions. */
#include <tezhip/d3d11.h>
#include <stdlib.h>

typedef struct {
    ID3D11Device5 *device;
    ID3D11DeviceContext4 *context;
    ID3D11Buffer *a, *b;
} D11;

void *d11_create(void) {
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *d = NULL;
    ID3D11DeviceContext *c = NULL;
    if (D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &c) != S_OK) return NULL;
    D11 *s = calloc(1, sizeof(D11));
    d->lpVtbl->QueryInterface(d, &IID_ID3D11Device5, (void **)&s->device);
    c->lpVtbl->QueryInterface(c, &IID_ID3D11DeviceContext4, (void **)&s->context);
    c->lpVtbl->Release(c);
    d->lpVtbl->Release(d);
    D3D11_BUFFER_DESC bd = {.ByteWidth = 4 << 20, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE};
    ID3D11Device *base = (ID3D11Device *)s->device;
    if (!s->device || !s->context || base->lpVtbl->CreateBuffer(base, &bd, NULL, &s->a) != S_OK ||
        base->lpVtbl->CreateBuffer(base, &bd, NULL, &s->b) != S_OK)
        return NULL;
    return s;
}

/* Releases the device; its reference count after. */
unsigned long d11_release(void *device) {
    D11 *s = device;
    s->a->lpVtbl->Release(s->a);
    s->b->lpVtbl->Release(s->b);
    s->context->lpVtbl->Release(s->context);
    unsigned long left = s->device->lpVtbl->Release(s->device);
    free(s);
    return left;
}

/* OpenSharedFence on an NT handle; NULL when refused. */
void *d11_open(void *device, void *handle) {
    D11 *s = device;
    ID3D11Fence *f = NULL;
    return s->device->lpVtbl->OpenSharedFence(s->device, handle, &IID_ID3D11Fence, (void **)&f) == S_OK ? f : NULL;
}

/* A fence (made SHARED when `shared`), and with `handle` its NT handle. */
void *d11_fence(void *device, int shared, void **handle) {
    D11 *s = device;
    ID3D11Fence *f = NULL;
    if (s->device->lpVtbl->CreateFence(s->device, 0, shared ? D3D11_FENCE_FLAG_SHARED : D3D11_FENCE_FLAG_NONE, &IID_ID3D11Fence,
                                       (void **)&f) != S_OK)
        return NULL;
    if (handle && f->lpVtbl->CreateSharedHandle(f, NULL, 0x10000000, NULL, handle) != S_OK) return NULL;
    return f;
}

void d11_fence_release(void *fence) { ((ID3D11Fence *)fence)->lpVtbl->Release(fence); }
unsigned long long d11_value(void *fence) { return ((ID3D11Fence *)fence)->lpVtbl->GetCompletedValue(fence); }
/* Waits on the CPU for the fence to have `value` (SetEventOnCompletion with NULL). */
int d11_await(void *fence, unsigned long long value) {
    return ((ID3D11Fence *)fence)->lpVtbl->SetEventOnCompletion(fence, value, NULL) == S_OK;
}

/* Some GPU work, then a Signal. */
int d11_signal(void *device, void *fence, unsigned long long value) {
    D11 *s = device;
    ID3D11DeviceContext *c = (ID3D11DeviceContext *)s->context;
    c->lpVtbl->CopyResource(c, (ID3D11Resource *)s->b, (ID3D11Resource *)s->a);
    c->lpVtbl->CopyResource(c, (ID3D11Resource *)s->a, (ID3D11Resource *)s->b);
    return s->context->lpVtbl->Signal(s->context, fence, value) == S_OK;
}

/* Long GPU work (64 MiB copied eight times), then a Signal. */
int d11_signal_long(void *device, void *fence, unsigned long long value) {
    D11 *s = device;
    ID3D11Device *base = (ID3D11Device *)s->device;
    D3D11_BUFFER_DESC bd = {.ByteWidth = 64 << 20, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE};
    ID3D11Buffer *a = NULL, *b = NULL;
    if (base->lpVtbl->CreateBuffer(base, &bd, NULL, &a) != S_OK || base->lpVtbl->CreateBuffer(base, &bd, NULL, &b) != S_OK) return 0;
    ID3D11DeviceContext *c = (ID3D11DeviceContext *)s->context;
    for (int k = 0; k < 4; ++k) {
        c->lpVtbl->CopyResource(c, (ID3D11Resource *)b, (ID3D11Resource *)a);
        c->lpVtbl->CopyResource(c, (ID3D11Resource *)a, (ID3D11Resource *)b);
    }
    a->lpVtbl->Release(a);
    b->lpVtbl->Release(b);
    return s->context->lpVtbl->Signal(s->context, fence, value) == S_OK;
}

int d11_wait(void *device, void *fence, unsigned long long value) {
    D11 *s = device;
    return s->context->lpVtbl->Wait(s->context, fence, value) == S_OK;
}
