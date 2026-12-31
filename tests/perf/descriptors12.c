// CPU time of Direct3D 12's descriptor writes and copies, ns a descriptor: the lower quartile of
// ROUNDS rounds over a whole heap. A driver keeps the views it has made, so later rounds write views already made.
//   clang -O2 -D_GNU_SOURCE -Iinclude -Iinclude/tezhip/stubs -Ibuild/directx-headers tests/perf/descriptors12.c libtezhip_d3d12.so libtezhip_dxgi.so
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum { COUNT = 4096, ROUNDS = 300, KIND = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV };
static ID3D12Device *d;
static SIZE_T step;

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e9 + t.tv_nsec;
}
static int order(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}
static D3D12_CPU_DESCRIPTOR_HANDLE heap(D3D12_DESCRIPTOR_HEAP_FLAGS flags) {
    D3D12_DESCRIPTOR_HEAP_DESC desc = {.Type = KIND, .NumDescriptors = COUNT, .Flags = flags};
    ID3D12DescriptorHeap *made = NULL;
    if (ID3D12Device_CreateDescriptorHeap(d, &desc, &IID_ID3D12DescriptorHeap, (void **)&made) != S_OK) exit(1);
    return ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(made);
}
static D3D12_CPU_DESCRIPTOR_HANDLE at(D3D12_CPU_DESCRIPTOR_HANDLE start, UINT k) {
    start.ptr += k * step;
    return start;
}
static void report(const char *name, double *times) {
    qsort(times, ROUNDS, sizeof *times, order);
    printf("%-28s %6.1f ns a descriptor\n", name, times[ROUNDS / 4]);
}

int main(void) {
    if (D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&d) != S_OK) return 1;
    step = ID3D12Device_GetDescriptorHandleIncrementSize(d, KIND);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = heap(D3D12_DESCRIPTOR_HEAP_FLAG_NONE), gpu = heap(D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE);
    D3D12_HEAP_PROPERTIES upload = {.Type = D3D12_HEAP_TYPE_UPLOAD}, local = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC bytes = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = COUNT * 256, .Height = 1, .DepthOrArraySize = 1,
                                 .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    D3D12_RESOURCE_DESC image = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = 64, .Height = 64, .DepthOrArraySize = 1,
                                 .MipLevels = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0}};
    ID3D12Resource *buffer = NULL, *texture = NULL;
    if (ID3D12Device_CreateCommittedResource(d, &upload, D3D12_HEAP_FLAG_NONE, &bytes, D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                                             &IID_ID3D12Resource, (void **)&buffer) != S_OK ||
        ID3D12Device_CreateCommittedResource(d, &local, D3D12_HEAP_FLAG_NONE, &image, D3D12_RESOURCE_STATE_COMMON, NULL,
                                             &IID_ID3D12Resource, (void **)&texture) != S_OK)
        return 1;
    D3D12_GPU_VIRTUAL_ADDRESS address = ID3D12Resource_GetGPUVirtualAddress(buffer);
    static double times[ROUNDS];
    for (int r = 0; r < ROUNDS; r++) {
        double start = now();
        for (UINT k = 0; k < COUNT; k++) {
            D3D12_CONSTANT_BUFFER_VIEW_DESC view = {address + k * 256, 256};
            ID3D12Device_CreateConstantBufferView(d, &view, at(gpu, k));
        }
        times[r] = (now() - start) / COUNT;
    }
    report("write constant buffer views", times);
    for (int r = 0; r < ROUNDS; r++) {
        double start = now();
        for (UINT k = 0; k < COUNT; k++) ID3D12Device_CreateShaderResourceView(d, texture, NULL, at(cpu, k));
        times[r] = (now() - start) / COUNT;
    }
    report("write texture views", times);
    for (UINT run = 1; run <= 1024; run = run == 1 ? 16 : run * 64) {
        for (int r = 0; r < ROUNDS; r++) {
            double start = now();
            for (UINT k = 0; k < COUNT; k += run) ID3D12Device_CopyDescriptorsSimple(d, run, at(gpu, k), at(cpu, k), KIND);
            times[r] = (now() - start) / COUNT;
        }
        char name[32];
        snprintf(name, sizeof name, "copy %u at a time", run);
        report(name, times);
    }
    return 0;
}
