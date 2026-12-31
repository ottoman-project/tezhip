/* Object interfaces: private data and SetName on the device and its children
 * (bytes, interfaces held and released, replacing, removing, sizes), an allocator another list
 * records into (E_INVALIDARG, as Direct3D answers), and GetDeviceRemovedReason after a list is
 * executed while still recording (DXGI_ERROR_INVALID_CALL, fences then at UINT64_MAX).
 * Also Direct3D's answers to D3D12CreateDevice without an output, below 11_0, at no level and at
 * a level Tezhip does not reach; a refused Map (the pointer left as it was); and root signatures
 * whose ranges overlap or wrap. */
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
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

#ifndef DXGI_ERROR_NOT_FOUND
#define DXGI_ERROR_NOT_FOUND ((HRESULT)0x887a0002)
#endif
#ifndef DXGI_ERROR_MORE_DATA
#define DXGI_ERROR_MORE_DATA ((HRESULT)0x887a0003)
#endif
#ifndef DXGI_ERROR_INVALID_CALL
#define DXGI_ERROR_INVALID_CALL ((HRESULT)0x887a0001)
#endif

static const GUID key_a = {0x1b2c3d4e, 0x1111, 0x2222, {1, 2, 3, 4, 5, 6, 7, 8}};
static const GUID key_b = {0x1b2c3d4e, 0x1111, 0x2222, {1, 2, 3, 4, 5, 6, 7, 9}};
static const GUID debug_name_w = {0x4cca5fd8, 0x921f, 0x42c8, {0x85, 0x66, 0x70, 0xca, 0xf2, 0xa9, 0xb7, 0x41}};

static void put(uint8_t *at, uint32_t value) { memcpy(at, &value, 4); }

/* One descriptor range: D3D12_DESCRIPTOR_RANGE's fields. */
typedef struct {
    uint32_t type, count, base, space, offset;
} Range;

/* A version 1.0 root signature of one table of `n` ranges (at most 4), visible to every stage. */
static HRESULT table_root(ID3D12Device *d, const Range *ranges, uint32_t n, ID3D12RootSignature **out) {
    uint8_t blob[44 + 24 + 12 + 8 + 4 * 20] = {0};
    uint32_t part = 24 + 12 + 8 + 20 * n;
    memcpy(blob, "DXBC", 4);
    put(blob + 20, 1);
    put(blob + 24, 44 + part);
    put(blob + 28, 1);
    put(blob + 32, 36);
    memcpy(blob + 36, "RTS0", 4);
    put(blob + 40, part);
    uint8_t *p = blob + 44;
    put(p, 1);         /* version */
    put(p + 4, 1);     /* parameters */
    put(p + 8, 24);    /* their offset */
    put(p + 16, part); /* static samplers' offset (none) */
    put(p + 24, D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE);
    put(p + 28, D3D12_SHADER_VISIBILITY_ALL);
    put(p + 32, 36);
    put(p + 36, n);
    put(p + 40, 44);
    for (uint32_t i = 0; i < n; ++i) {
        uint8_t *r = p + 44 + 20 * i;
        put(r, ranges[i].type);
        put(r + 4, ranges[i].count);
        put(r + 8, ranges[i].base);
        put(r + 12, ranges[i].space);
        put(r + 16, ranges[i].offset);
    }
    *out = NULL;
    HRESULT hr = ID3D12Device_CreateRootSignature(d, 0, blob, 44 + part, &IID_ID3D12RootSignature, (void **)out);
    if (*out) ID3D12RootSignature_Release(*out);
    return hr;
}

static ULONG refs(IUnknown *u) {
    IUnknown_AddRef(u);
    return IUnknown_Release(u);
}

/* Private data on an object reached through its ID3D12Object methods. */
static int check_private(ID3D12Object *o, IUnknown *held) {
    UINT size = 0;
    char out[16];
    EXPECT(ID3D12Object_GetPrivateData(o, &key_a, &size, NULL) == DXGI_ERROR_NOT_FOUND && size == 0);
    EXPECT(ID3D12Object_SetPrivateData(o, &key_a, 5, "hello") == S_OK);
    size = 0;
    EXPECT(ID3D12Object_GetPrivateData(o, &key_a, &size, NULL) == S_OK && size == 5);
    size = 4;
    EXPECT(ID3D12Object_GetPrivateData(o, &key_a, &size, out) == DXGI_ERROR_MORE_DATA && size == 5);
    size = sizeof(out);
    EXPECT(ID3D12Object_GetPrivateData(o, &key_a, &size, out) == S_OK && size == 5 && !memcmp(out, "hello", 5));
    /* Replacing, then removing (S_FALSE when nothing is there). */
    EXPECT(ID3D12Object_SetPrivateData(o, &key_a, 2, "hi") == S_OK);
    size = sizeof(out);
    EXPECT(ID3D12Object_GetPrivateData(o, &key_a, &size, out) == S_OK && size == 2 && !memcmp(out, "hi", 2));
    EXPECT(ID3D12Object_SetPrivateData(o, &key_a, 0, NULL) == S_OK);
    EXPECT(ID3D12Object_SetPrivateData(o, &key_a, 0, NULL) == S_FALSE);
    /* An interface, held while stored and handed out with a reference. */
    ULONG before = refs(held);
    EXPECT(ID3D12Object_SetPrivateDataInterface(o, &key_b, held) == S_OK && refs(held) == before + 1);
    IUnknown *got = NULL;
    size = sizeof(got);
    EXPECT(ID3D12Object_GetPrivateData(o, &key_b, &size, &got) == S_OK && got == held && size == sizeof(got));
    EXPECT(refs(held) == before + 2);
    IUnknown_Release(got);
    /* Replaced by bytes: the interface is released. */
    EXPECT(ID3D12Object_SetPrivateData(o, &key_b, 1, "x") == S_OK && refs(held) == before);
    /* SetName stores the wide (UTF-16) name under WKPDID_D3DDebugObjectNameW. */
    EXPECT(ID3D12Object_SetName(o, u"tezhip") == S_OK);
    size = 0;
    EXPECT(ID3D12Object_GetPrivateData(o, &debug_name_w, &size, NULL) == S_OK && size == sizeof(u"tezhip"));
    /* Left for the object's release, holding the interface again. */
    EXPECT(ID3D12Object_SetPrivateDataInterface(o, &key_b, held) == S_OK && refs(held) == before + 1);
    return 0;
}

int main(void) {
    ID3D12Device *d = NULL, *other = NULL;
    /* Without an output, S_FALSE whatever the interface; no device below 11_0. */
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, NULL) == S_FALSE);
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12DeviceChild, NULL) == S_FALSE);
    EXPECT(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_10_1, &IID_ID3D12Device, (void **)&d) == E_INVALIDARG && !d);
    EXPECT(D3D12CreateDevice(NULL, 0, &IID_ID3D12Device, (void **)&d) == E_INVALIDARG && !d);
    EXPECT(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_12_2, &IID_ID3D12Device, (void **)&d) == DXGI_ERROR_UNSUPPORTED && !d);
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&other) == S_OK && other != d);
    EXPECT(ID3D12Device_GetDeviceRemovedReason(d) == S_OK);
    D3D12_COMMAND_QUEUE_DESC desc = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL, *l2 = NULL;
    ID3D12Fence *f = NULL, *g = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &desc, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, desc.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    /* The interface every object holds: another device's fence, so that `d` releasing it is seen. */
    EXPECT(ID3D12Device_CreateFence(other, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&g) == S_OK);
    ULONG g_refs = refs((IUnknown *)g);
    EXPECT(check_private((ID3D12Object *)d, (IUnknown *)g) == 0);
    EXPECT(check_private((ID3D12Object *)q, (IUnknown *)g) == 0);
    EXPECT(check_private((ID3D12Object *)a, (IUnknown *)g) == 0);
    EXPECT(check_private((ID3D12Object *)f, (IUnknown *)g) == 0);
    EXPECT(refs((IUnknown *)g) == g_refs + 4);
    /* A child's release drops what it held. */
    ID3D12Fence_Release(f);
    EXPECT(refs((IUnknown *)g) == g_refs + 3);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);

    /* A refused Map leaves the pointer as it was. */
    D3D12_HEAP_PROPERTIES gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 256, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *buffer = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COMMON, NULL,
                                                &IID_ID3D12Resource, (void **)&buffer) == S_OK);
    void *mapped = (void *)buffer;
    EXPECT(ID3D12Resource_Map(buffer, 0, NULL, &mapped) == E_INVALIDARG && mapped == (void *)buffer);
    ID3D12Resource_Release(buffer);

    /* Root signatures: an unbounded range and a bounded one overlap in one space, not across
     * spaces or classes; two unbounded ones overlap; a table's offsets must not wrap. */
    ID3D12RootSignature *root = NULL;
    const Range spaces[] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT32_MAX, 0, 0, 0}, {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 16, 1, 16}};
    EXPECT(table_root(d, spaces, 2, &root) == S_OK);
    const Range same[] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT32_MAX, 0, 0, 0}, {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 16, 0, 16}};
    EXPECT(table_root(d, same, 2, &root) == E_INVALIDARG);
    const Range classes[] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT32_MAX, 0, 0, 0}, {D3D12_DESCRIPTOR_RANGE_TYPE_CBV, 1, 16, 0, 16}};
    EXPECT(table_root(d, classes, 2, &root) == S_OK);
    const Range unbounded[] = {{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, UINT32_MAX, 4, 0, 0}, {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, UINT32_MAX, 0, 0, 16}};
    EXPECT(table_root(d, unbounded, 2, &root) == E_INVALIDARG);
    const Range wraps[] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0x1001, 0, 0, 0xfffff000}};
    EXPECT(table_root(d, wraps, 1, &root) == E_INVALIDARG);
    const Range fits[] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0xfff, 0, 0, 0xfffff000}};
    EXPECT(table_root(d, fits, 1, &root) == S_OK);

    /* One recording list per allocator. */
    EXPECT(ID3D12Device_CreateCommandList(d, 0, desc.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, desc.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l2) ==
           E_INVALIDARG);
    EXPECT(ID3D12GraphicsCommandList_Reset(l, a, NULL) == E_FAIL);

    /* Executing a list still recording removes the device. */
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12Device_GetDeviceRemovedReason(d) == DXGI_ERROR_INVALID_CALL);
    EXPECT(ID3D12Fence_GetCompletedValue(f) == UINT64_MAX);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == DXGI_ERROR_DEVICE_REMOVED);

    ID3D12GraphicsCommandList_Release(l);
    ID3D12Fence_Release(f);
    ID3D12CommandAllocator_Release(a);
    ID3D12CommandQueue_Release(q);
    /* The device's own private data, released with it. */
    EXPECT(refs((IUnknown *)g) == g_refs + 1);
    EXPECT(ID3D12Device_Release(d) == 0);
    EXPECT(refs((IUnknown *)g) == g_refs);
    EXPECT(ID3D12Fence_Release(g) == 0);
    EXPECT(ID3D12Device_Release(other) == 0);
    printf("d3d12 objects: ok\n");
    return 0;
}
