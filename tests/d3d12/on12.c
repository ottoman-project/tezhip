/* Direct3D 11 on 12: D3D11On12CreateDevice over a D3D12 device; both targets (host Vulkan wraps
 * nothing).
 * - The 11on12 device answers ID3D11On12Device to 2, a plain D3D11 device does not; GetD3D12Device answers the D3D12
 *   device.
 * - A D3D12 render target (not made SHARED) wrapped with the render target bind flag alone (its D3D11 bind flags): D3D12 clears it
 *   red and D3D11 reads red (ordered through the share registry); D3D11 clears it green, ReleaseWrappedResources, and
 *   D3D12 reads green.
 * - A D3D12 buffer wrapped: D3D11 reads what D3D12 copied into it.
 * - UnwrapUnderlyingResource answers the D3D12 resource itself; ReturnUnderlyingResource waits for a fence's value.
 * - The wrapped resources hold the D3D12 ones, and the 11on12 device the D3D12 device, until they go. */
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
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

int o11_create(void *device12, void *queue12);
int o11_plain_answers(void);
void *o11_device12(const void *iid);
long o11_wrap(void *resource12, unsigned bind, int buffer, void **out);
unsigned o11_texture_bind(void *texture);
void o11_acquire(void *resource);
void o11_release_wrapped(void *resource);
int o11_clear(void *texture, const float color[4]);
int o11_read_texture(void *texture, unsigned side, unsigned *out);
int o11_resolve_clear(void *texture, DXGI_FORMAT format, unsigned side, unsigned *out, const float color[4]);
int o11_read_buffer(void *buffer, unsigned bytes, void *out);
void *o11_unwrap(void *resource, void *queue12, const void *iid);
long o11_return(void *resource, unsigned long long value, void *fence12);
unsigned long o11_release_object(void *object);
void o11_flush(void);
unsigned long o11_close(void);

static ID3D12Device *d;
static ID3D12CommandQueue *q;
static ID3D12CommandAllocator *a;
static ID3D12GraphicsCommandList *l;
static ID3D12Fence *f;
static UINT64 value;

static int run(int wait) {
    if (ID3D12GraphicsCommandList_Close(l) != S_OK) return 0;
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    if (wait) {
        if (ID3D12CommandQueue_Signal(q, f, ++value) != S_OK || ID3D12Fence_SetEventOnCompletion(f, value, NULL) != S_OK) return 0;
        if (ID3D12CommandAllocator_Reset(a) != S_OK) return 0;
    }
    return ID3D12GraphicsCommandList_Reset(l, a, NULL) == S_OK;
}
static ID3D12Resource *committed(D3D12_HEAP_TYPE type, const D3D12_RESOURCE_DESC *desc, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type, .CreationNodeMask = 1, .VisibleNodeMask = 1};
    ID3D12Resource *r = NULL;
    return ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, desc, state, NULL, &IID_ID3D12Resource, (void **)&r) == S_OK ? r : NULL;
}
static D3D12_RESOURCE_DESC buffer_desc(UINT64 bytes) {
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = bytes, .Height = 1, .DepthOrArraySize = 1, .MipLevels = 1,
                                .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    return desc;
}
static int clear(ID3D12Resource *texture, const float color[4]) {
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    ID3D12DescriptorHeap *heap = NULL;
    if (ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&heap) != S_OK) return 0;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap);
    ID3D12Device_CreateRenderTargetView(d, texture, NULL, rtv);
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv, color, 0, NULL);
    ID3D12DescriptorHeap_Release(heap);
    return 1;
}
static int read_texture(ID3D12Resource *texture, UINT side, unsigned *out) {
    D3D12_RESOURCE_DESC bd = buffer_desc(256 * side);
    ID3D12Resource *readback = committed(D3D12_HEAP_TYPE_READBACK, &bd, D3D12_RESOURCE_STATE_COPY_DEST);
    if (!readback) return 0;
    D3D12_TEXTURE_COPY_LOCATION to = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                                      .PlacedFootprint = {.Offset = 0, .Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, side, side, 1, 256}}};
    D3D12_TEXTURE_COPY_LOCATION from = {.pResource = texture, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 0};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    if (!run(1)) return 0;
    void *bytes = NULL;
    if (ID3D12Resource_Map(readback, 0, NULL, &bytes) != S_OK) return 0;
    for (UINT y = 0; y < side; ++y) memcpy(out + y * side, (char *)bytes + 256 * y, side * 4);
    ID3D12Resource_Unmap(readback, 0, NULL);
    ID3D12Resource_Release(readback);
    return 1;
}
static int all(const unsigned *texels, unsigned count, unsigned v) {
    for (unsigned k = 0; k < count; ++k)
        if (texels[k] != v) {
            fprintf(stderr, "texel %u: %08x, expected %08x\n", k, texels[k], v);
            return 0;
        }
    return 1;
}

int main(void) {
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);

    /* The device and its faces. */
    EXPECT(o11_create(d, q));
    EXPECT(!o11_plain_answers());
    ID3D12Device *again = o11_device12(&IID_ID3D12Device);
    EXPECT(again == d);
    ID3D12Device_Release(again);

    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = 64, .Height = 64, .DepthOrArraySize = 1, .MipLevels = 1,
                              .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0}, .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    /* Small resources share memory: the wrapped one is not the first there. */
    ID3D12Resource *before = committed(D3D12_HEAP_TYPE_DEFAULT, &td, D3D12_RESOURCE_STATE_RENDER_TARGET);
    EXPECT(before);
    ID3D12Resource *tex = committed(D3D12_HEAP_TYPE_DEFAULT, &td, D3D12_RESOURCE_STATE_RENDER_TARGET);
    EXPECT(tex);
    void *t11 = NULL;
    const char *target = getenv("TEZHIP_D3D12_TARGET");
#ifdef __APPLE__
    const int refuses = target && strcmp(target, "metal"); /* MoltenVK exports no memory */
#else
    const int refuses = 0;
    (void)target;
#endif
    if (refuses) {
        EXPECT(o11_wrap(tex, 0x20 | 0x8, 0, &t11) == E_INVALIDARG && !t11);
        ID3D12Resource_Release(tex);
        ID3D12Resource_Release(before);
        EXPECT(o11_close() == 0);
        printf("on12: no wrapping on MoltenVK\n");
        return 0;
    }

    /* A wrapped texture, each side seeing the other's clear. */
    EXPECT(o11_wrap(tex, 0x20, 0, &t11) == S_OK && t11);
    EXPECT(o11_texture_bind(t11) == 0x20); /* the flags given, not the D3D12 resource's (render target and shader resource) */
    static const float red[4] = {1, 0, 0, 1}, green[4] = {0, 1, 0, 1};
    static const float grey[4] = {1, 1, 1, 1};
    EXPECT(clear(before, grey) && clear(tex, red) && run(0));
    o11_acquire(t11);
    static unsigned texels[64 * 64];
    EXPECT(o11_read_texture(t11, 64, texels) && all(texels, 64 * 64, 0xff0000ff));
    EXPECT(o11_clear(t11, green));
    o11_release_wrapped(t11);
    EXPECT(read_texture(tex, 64, texels) && all(texels, 64 * 64, 0xff00ff00));

    /* A wrapped texture D3D12 has not used yet: D3D11's clear stays, and the zeros D3D12 makes textures of come before it. */
    ID3D12Resource *fresh = committed(D3D12_HEAP_TYPE_DEFAULT, &td, D3D12_RESOURCE_STATE_RENDER_TARGET);
    void *f11 = NULL;
    EXPECT(fresh && o11_wrap(fresh, 0x20, 0, &f11) == S_OK && f11);
    o11_acquire(f11);
    EXPECT(o11_clear(f11, green));
    o11_release_wrapped(f11);
    EXPECT(read_texture(fresh, 64, texels) && all(texels, 64 * 64, 0xff00ff00));
    EXPECT(o11_release_object(f11) == 0);
    ID3D12Resource_Release(fresh);

    /* A wrapped buffer. */
    D3D12_RESOURCE_DESC bd = buffer_desc(1 << 16);
    ID3D12Resource *buf = committed(D3D12_HEAP_TYPE_DEFAULT, &bd, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource *upload = committed(D3D12_HEAP_TYPE_UPLOAD, &bd, D3D12_RESOURCE_STATE_GENERIC_READ);
    EXPECT(buf && upload);
    void *b11 = NULL;
    EXPECT(o11_wrap(buf, 0x8, 1, &b11) == S_OK && b11);
    unsigned *mapped = NULL;
    EXPECT(ID3D12Resource_Map(upload, 0, NULL, (void **)&mapped) == S_OK);
    for (unsigned k = 0; k < (1 << 14); ++k) mapped[k] = k * 7 + 3;
    ID3D12Resource_Unmap(upload, 0, NULL);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, buf, 0, upload, 0, 1 << 16);
    EXPECT(run(0));
    static unsigned words[1 << 14];
    EXPECT(o11_read_buffer(b11, 1 << 16, words));
    for (unsigned k = 0; k < (1 << 14); ++k) EXPECT(words[k] == k * 7 + 3);

    /* Unwrap and return. */
    ID3D12Resource *unwrapped = o11_unwrap(t11, q, &IID_ID3D12Resource);
    EXPECT(unwrapped == tex);
    ID3D12Resource_Release(unwrapped);
    EXPECT(ID3D12CommandQueue_Signal(q, f, ++value) == S_OK);
    EXPECT(o11_return(t11, value, f) == S_OK && ID3D12Fence_GetCompletedValue(f) >= value);

    /* The D3D12 resources live while the wrapped ones do. */
    ID3D12Resource_AddRef(tex);
    EXPECT(ID3D12Resource_Release(tex) == 2);
    EXPECT(o11_release_object(t11) == 0);
    EXPECT(ID3D12Resource_Release(tex) == 0);
    EXPECT(o11_release_object(b11) == 0);
    /* Its neighbour kept its own. */
    EXPECT(read_texture(before, 64, texels) && all(texels, 64 * 64, 0xffffffff));
    static const float blue[4] = {0, 0, 1, 1};
    EXPECT(clear(before, blue) && read_texture(before, 64, texels) && all(texels, 64 * 64, 0xffff0000));
    /* A typeless multisampled one, which Metal may keep in another texture until it is wrapped: with contents and a target
       view from before that. */
    td.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
    td.SampleDesc.Count = 4;
    ID3D12Resource *multi = committed(D3D12_HEAP_TYPE_DEFAULT, &td, D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    ID3D12DescriptorHeap *heap = NULL;
    EXPECT(multi && ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&heap) == S_OK);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap);
    D3D12_RENDER_TARGET_VIEW_DESC vd = {.Format = DXGI_FORMAT_R8G8B8A8_UNORM, .ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMS};
    ID3D12Device_CreateRenderTargetView(d, multi, &vd, rtv);
    static const float yellow[4] = {1, 1, 0, 1};
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv, blue, 0, NULL);
    EXPECT(run(1));
    void *m11 = NULL;
    EXPECT(o11_wrap(multi, 0x20, 0, &m11) == S_OK);
    o11_acquire(m11);
    EXPECT(o11_resolve_clear(m11, DXGI_FORMAT_R8G8B8A8_UNORM, 64, texels, yellow) && all(texels, 64 * 64, 0xffff0000));
    o11_release_wrapped(m11);
    o11_flush();
    D3D12_RESOURCE_BARRIER barrier = {.Transition = {multi, 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
    ID3D12GraphicsCommandList_ResolveSubresource(l, before, 0, multi, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    EXPECT(read_texture(before, 64, texels) && all(texels, 64 * 64, 0xff00ffff));
    EXPECT(o11_release_object(m11) == 0);
    ID3D12DescriptorHeap_Release(heap);
    ID3D12Resource_Release(multi);
    ID3D12Resource_Release(before);
    ID3D12Resource_Release(buf);
    ID3D12Resource_Release(upload);
    EXPECT(o11_close() == 0);
    ID3D12Fence_Release(f);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12CommandQueue_Release(q);
    EXPECT(ID3D12Device_Release(d) == 0);
    printf("on12: ok\n");
    return 0;
}
