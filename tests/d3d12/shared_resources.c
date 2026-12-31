/* Shared resources: D3D12 committed resources made with D3D12_HEAP_FLAG_SHARED, shared through NT
 * handles with D3D11 and another D3D12 device; both targets (MoltenVK exports no memory: there the handles are refused).
 * - A D3D12 texture shared, then cleared red by D3D12: D3D11 opens it (its description D3D12's) and reads red, its copy
 *   ordered after D3D12's clear through the share registry; D3D11 clears it green and flushes; D3D12 reads green.
 * - A D3D11 texture shared and cleared blue: D3D12 opens it, with its description, and reads blue.
 * - A buffer shared between two D3D12 devices: the second reads what the first copied into it; D3D11 opens it too, reads
 *   it, and its (staged) update reaches D3D12. A D3D11 buffer shared: D3D12 opens it, with its size, and reads it.
 * - A named handle opened by name. Refusals: an unshared resource's handle, SHARED in an UPLOAD heap. */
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

int r11_create(void);
unsigned long r11_release(void);
void r11_flush(void);
void *r11_open_texture(void *handle, unsigned *width, unsigned *format);
void r11_release_object(void *object);
int r11_clear(void *texture, const float color[4]);
int r11_read(void *texture, unsigned side, unsigned *out);
void *r11_shared_texture(unsigned side, const float color[4], void **handle);
void *r11_open_buffer(void *handle, unsigned *bytes);
int r11_read_buffer(void *buffer, unsigned bytes, void *out);
void r11_update_buffer(void *buffer, const void *data);
void *r11_shared_buffer(unsigned bytes, const void *data, void **handle);

typedef struct {
    ID3D12Device *device;
    ID3D12CommandQueue *queue;
    ID3D12CommandAllocator *allocator;
    ID3D12GraphicsCommandList *list;
    ID3D12Fence *fence;
    UINT64 value;
} D12;

static int open_device(D12 *s) {
    memset(s, 0, sizeof(*s));
    if (D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&s->device) != S_OK) return 0;
    D3D12_COMMAND_QUEUE_DESC desc = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    return ID3D12Device_CreateCommandQueue(s->device, &desc, &IID_ID3D12CommandQueue, (void **)&s->queue) == S_OK &&
           ID3D12Device_CreateCommandAllocator(s->device, desc.Type, &IID_ID3D12CommandAllocator, (void **)&s->allocator) == S_OK &&
           ID3D12Device_CreateCommandList(s->device, 0, desc.Type, s->allocator, NULL, &IID_ID3D12GraphicsCommandList, (void **)&s->list) == S_OK &&
           ID3D12Device_CreateFence(s->device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&s->fence) == S_OK;
}
/* Closes and executes the list, waits for it on the CPU when `wait`, and resets it. */
static int run(D12 *s, int wait) {
    if (ID3D12GraphicsCommandList_Close(s->list) != S_OK) return 0;
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)s->list};
    ID3D12CommandQueue_ExecuteCommandLists(s->queue, 1, lists);
    if (wait) {
        if (ID3D12CommandQueue_Signal(s->queue, s->fence, ++s->value) != S_OK || ID3D12Fence_SetEventOnCompletion(s->fence, s->value, NULL) != S_OK)
            return 0;
        if (ID3D12CommandAllocator_Reset(s->allocator) != S_OK) return 0;
    }
    return ID3D12GraphicsCommandList_Reset(s->list, s->allocator, NULL) == S_OK;
}
static ID3D12Resource *committed(D12 *s, D3D12_HEAP_TYPE type, D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC *desc, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type, .CreationNodeMask = 1, .VisibleNodeMask = 1};
    ID3D12Resource *r = NULL;
    return ID3D12Device_CreateCommittedResource(s->device, &heap, flags, desc, state, NULL, &IID_ID3D12Resource, (void **)&r) == S_OK ? r : NULL;
}
static D3D12_RESOURCE_DESC texture_desc(UINT side) {
    D3D12_RESOURCE_DESC d = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = side, .Height = side, .DepthOrArraySize = 1,
                             .MipLevels = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0},
                             .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    return d;
}
static D3D12_RESOURCE_DESC buffer_desc(UINT64 bytes) {
    D3D12_RESOURCE_DESC d = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = bytes, .Height = 1, .DepthOrArraySize = 1, .MipLevels = 1,
                             .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    return d;
}
/* Records a clear of `texture` to `color` through a fresh render target view. */
static int clear(D12 *s, ID3D12Resource *texture, const float color[4]) {
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    ID3D12DescriptorHeap *heap = NULL;
    if (ID3D12Device_CreateDescriptorHeap(s->device, &hd, &IID_ID3D12DescriptorHeap, (void **)&heap) != S_OK) return 0;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap);
    ID3D12Device_CreateRenderTargetView(s->device, texture, NULL, rtv);
    ID3D12GraphicsCommandList_ClearRenderTargetView(s->list, rtv, color, 0, NULL);
    ID3D12DescriptorHeap_Release(heap);
    return 1;
}
/* A side x side RGBA8 texture's texels, through a readback buffer. */
static int read_texture(D12 *s, ID3D12Resource *texture, UINT side, unsigned *out) {
    D3D12_RESOURCE_DESC bd = buffer_desc(256 * side);
    ID3D12Resource *readback = committed(s, D3D12_HEAP_TYPE_READBACK, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST);
    if (!readback) return 0;
    D3D12_TEXTURE_COPY_LOCATION to = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                                      .PlacedFootprint = {.Offset = 0, .Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, side, side, 1, 256}}};
    D3D12_TEXTURE_COPY_LOCATION from = {.pResource = texture, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 0};
    ID3D12GraphicsCommandList_CopyTextureRegion(s->list, &to, 0, 0, 0, &from, NULL);
    if (!run(s, 1)) return 0;
    void *bytes = NULL;
    if (ID3D12Resource_Map(readback, 0, NULL, &bytes) != S_OK) return 0;
    for (UINT y = 0; y < side; ++y) memcpy(out + y * side, (char *)bytes + 256 * y, side * 4);
    ID3D12Resource_Unmap(readback, 0, NULL);
    ID3D12Resource_Release(readback);
    return 1;
}
static int all(const unsigned *texels, unsigned count, unsigned value) {
    for (unsigned k = 0; k < count; ++k)
        if (texels[k] != value) {
            fprintf(stderr, "texel %u: %08x, expected %08x\n", k, texels[k], value);
            return 0;
        }
    return 1;
}
static void close_device(D12 *s) {
    ID3D12Fence_Release(s->fence);
    ID3D12GraphicsCommandList_Release(s->list);
    ID3D12CommandAllocator_Release(s->allocator);
    ID3D12CommandQueue_Release(s->queue);
}

int main(void) {
    D12 one, two;
    EXPECT(open_device(&one) && open_device(&two) && r11_create());
    D3D12_RESOURCE_DESC td = texture_desc(64);
    ID3D12Resource *plain = committed(&one, D3D12_HEAP_TYPE_DEFAULT, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12Resource *tex = committed(&one, D3D12_HEAP_TYPE_DEFAULT, D3D12_HEAP_FLAG_SHARED, &td, D3D12_RESOURCE_STATE_RENDER_TARGET);
    EXPECT(plain && tex);
    D3D12_RESOURCE_DESC ud = buffer_desc(1 << 16);
    EXPECT(!committed(&one, D3D12_HEAP_TYPE_UPLOAD, D3D12_HEAP_FLAG_SHARED, &ud, D3D12_RESOURCE_STATE_GENERIC_READ));
    HANDLE handle = NULL;
    EXPECT(ID3D12Device_CreateSharedHandle(one.device, (ID3D12DeviceChild *)plain, NULL, 0x10000000, NULL, &handle) == E_INVALIDARG && !handle);
#ifdef __APPLE__
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    if (target && strcmp(target, "metal")) {
        EXPECT(ID3D12Device_CreateSharedHandle(one.device, (ID3D12DeviceChild *)tex, NULL, 0x10000000, NULL, &handle) == E_INVALIDARG);
        printf("shared resources: none on host Vulkan\n");
        return 0;
    }
#endif

    /* A D3D12 texture on D3D11, each seeing the other's clear in order. */
    EXPECT(ID3D12Device_CreateSharedHandle(one.device, (ID3D12DeviceChild *)tex, NULL, 0x10000000, NULL, &handle) == S_OK && handle);
    static const float red[4] = {1, 0, 0, 1}, green[4] = {0, 1, 0, 1}, blue[4] = {0, 0, 1, 1};
    EXPECT(clear(&one, tex, red) && run(&one, 0));
    unsigned width = 0, format = 0;
    void *t11 = r11_open_texture(handle, &width, &format);
    EXPECT(t11 && width == 64 && format == DXGI_FORMAT_R8G8B8A8_UNORM);
    static unsigned texels[64 * 64];
    EXPECT(r11_read(t11, 64, texels) && all(texels, 64 * 64, 0xff0000ff));
    EXPECT(r11_clear(t11, green));
    r11_flush();
    EXPECT(read_texture(&one, tex, 64, texels) && all(texels, 64 * 64, 0xff00ff00));

    /* A D3D11 texture on D3D12. */
    HANDLE handle11 = NULL;
    void *shared11 = r11_shared_texture(32, blue, &handle11);
    EXPECT(shared11 && handle11);
    ID3D12Resource *opened = NULL;
    EXPECT(ID3D12Device_OpenSharedHandle(one.device, handle11, &IID_ID3D12Resource, (void **)&opened) == S_OK && opened);
    D3D12_RESOURCE_DESC od;
    od = ID3D12Resource_GetDesc(opened);
    EXPECT(od.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && od.Width == 32 && od.Height == 32 && od.Format == DXGI_FORMAT_R8G8B8A8_UNORM &&
           (od.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET));
    EXPECT(read_texture(&one, opened, 32, texels) && all(texels, 32 * 32, 0xffff0000));

    /* A buffer between two D3D12 devices. */
    D3D12_RESOURCE_DESC bd = buffer_desc(1 << 16);
    ID3D12Resource *buf = committed(&one, D3D12_HEAP_TYPE_DEFAULT, D3D12_HEAP_FLAG_SHARED, &bd, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource *upload = committed(&one, D3D12_HEAP_TYPE_UPLOAD, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *readback = committed(&two, D3D12_HEAP_TYPE_READBACK, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(buf && upload && readback);
    HANDLE bh = NULL;
    ID3D12Resource *bopened = NULL;
    EXPECT(ID3D12Device_CreateSharedHandle(one.device, (ID3D12DeviceChild *)buf, NULL, 0x10000000, NULL, &bh) == S_OK);
    EXPECT(ID3D12Device_OpenSharedHandle(two.device, bh, &IID_ID3D12Resource, (void **)&bopened) == S_OK && bopened);
    od = ID3D12Resource_GetDesc(bopened);
    EXPECT(od.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER && od.Width == (1 << 16));
    unsigned *mapped = NULL;
    EXPECT(ID3D12Resource_Map(upload, 0, NULL, (void **)&mapped) == S_OK);
    for (unsigned k = 0; k < (1 << 14); ++k) mapped[k] = k * 2654435761u;
    ID3D12Resource_Unmap(upload, 0, NULL);
    ID3D12GraphicsCommandList_CopyBufferRegion(one.list, buf, 0, upload, 0, 1 << 16);
    EXPECT(run(&one, 0));
    ID3D12GraphicsCommandList_CopyBufferRegion(two.list, readback, 0, bopened, 0, 1 << 16);
    EXPECT(run(&two, 1));
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&mapped) == S_OK);
    for (unsigned k = 0; k < (1 << 14); ++k) EXPECT(mapped[k] == k * 2654435761u);
    ID3D12Resource_Unmap(readback, 0, NULL);

    /* The D3D12 buffer on D3D11: it reads what D3D12 copied in, and its update (staged) reaches D3D12. */
    unsigned bytes = 0;
    void *b11 = r11_open_buffer(bh, &bytes);
    EXPECT(b11 && bytes == (1 << 16));
    static unsigned words[1 << 14];
    EXPECT(r11_read_buffer(b11, 1 << 16, words));
    for (unsigned k = 0; k < (1 << 14); ++k) EXPECT(words[k] == k * 2654435761u);
    for (unsigned k = 0; k < (1 << 14); ++k) words[k] = ~k;
    r11_update_buffer(b11, words);
    r11_flush();
    ID3D12GraphicsCommandList_CopyBufferRegion(two.list, readback, 0, bopened, 0, 1 << 16);
    EXPECT(run(&two, 1));
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&mapped) == S_OK);
    for (unsigned k = 0; k < (1 << 14); ++k) EXPECT(mapped[k] == ~k);
    ID3D12Resource_Unmap(readback, 0, NULL);

    /* A D3D11 buffer on D3D12. */
    for (unsigned k = 0; k < (1 << 14); ++k) words[k] = k ^ 0x5a5a5a5a;
    HANDLE bh11 = NULL;
    void *shared_b11 = r11_shared_buffer(1 << 16, words, &bh11);
    ID3D12Resource *b12 = NULL;
    EXPECT(shared_b11 && ID3D12Device_OpenSharedHandle(two.device, bh11, &IID_ID3D12Resource, (void **)&b12) == S_OK);
    od = ID3D12Resource_GetDesc(b12);
    EXPECT(od.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER && od.Width == (1 << 16));
    ID3D12GraphicsCommandList_CopyBufferRegion(two.list, readback, 0, b12, 0, 1 << 16);
    EXPECT(run(&two, 1));
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&mapped) == S_OK);
    for (unsigned k = 0; k < (1 << 14); ++k) EXPECT(mapped[k] == (k ^ 0x5a5a5a5a));
    ID3D12Resource_Unmap(readback, 0, NULL);

    HANDLE named = NULL, again = NULL;
    const WCHAR *name = (const WCHAR *)u"tezhip-shared-texture";
    EXPECT(ID3D12Device_CreateSharedHandle(one.device, (ID3D12DeviceChild *)tex, NULL, 0x10000000, name, &named) == S_OK);
    EXPECT(ID3D12Device_OpenSharedHandleByName(two.device, name, 0x10000000, &again) == S_OK && again);
    ID3D12Resource *by_name = NULL;
    EXPECT(ID3D12Device_OpenSharedHandle(two.device, again, &IID_ID3D12Resource, (void **)&by_name) == S_OK);
    od = ID3D12Resource_GetDesc(by_name);
    EXPECT(od.Width == 64 && od.Height == 64);
    EXPECT(read_texture(&two, by_name, 64, texels) && all(texels, 64 * 64, 0xff00ff00));

    ID3D12Resource_Release(by_name);
    ID3D12Resource_Release(b12);
    r11_release_object(shared_b11);
    r11_release_object(b11);
    ID3D12Resource_Release(bopened);
    ID3D12Resource_Release(readback);
    ID3D12Resource_Release(upload);
    ID3D12Resource_Release(buf);
    ID3D12Resource_Release(opened);
    r11_release_object(shared11);
    r11_release_object(t11);
    ID3D12Resource_Release(tex);
    ID3D12Resource_Release(plain);
    close_device(&one);
    close_device(&two);
    EXPECT(ID3D12Device_Release(one.device) == 0 && ID3D12Device_Release(two.device) == 0);
    EXPECT(r11_release() == 0);
    printf("shared resources: ok\n");
    return 0;
}
