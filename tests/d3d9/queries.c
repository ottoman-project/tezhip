// Tezhip's Direct3D 9 queries: which types CreateQuery offers (an unsupported one leaves the
// output as it was); occlusion queries counting the samples of quads of 4, 16 and 64 pixels, within a pass, across
// passes and overlapping, and none for a draw failing its depth test; Issue's rules; timestamps rising, their
// rate given, not disjoint.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 8

struct vertex { float x, y, z, rhw; DWORD color; };

// A quad over pixels [0, side) at depth z.
static int quad(IDirect3DDevice9 *device, int side, float z) {
    const float l = -0.5f, r = side - 0.5f;
    const struct vertex v[4] = {{l, l, z, 1, 0xffffffff}, {r, l, z, 1, 0xffffffff}, {l, r, z, 1, 0xffffffff}, {r, r, z, 1, 0xffffffff}};
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, v, sizeof v[0]) == D3D_OK);
    return 0;
}

// A query's DWORD (or 64-bit) result, flushing until it is ready.
static int result(IDirect3DQuery9 *query, void *data, DWORD size) {
    // Up to five seconds: the work completes when the GPU's does.
    HRESULT hr;
    const clock_t start = clock();
    while ((hr = query->lpVtbl->GetData(query, data, size, D3DGETDATA_FLUSH)) == S_FALSE && clock() - start < 5 * CLOCKS_PER_SEC) {}
    EXPECT(hr == D3D_OK);
    return 0;
}

int main(void) {
    void *layer = layer_metal(SIZE, SIZE);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS parameters;
    memset(&parameters, 0, sizeof parameters);
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    parameters.BackBufferWidth = SIZE;
    parameters.BackBufferHeight = SIZE;
    parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
    parameters.EnableAutoDepthStencil = TRUE;
    parameters.AutoDepthStencilFormat = D3DFMT_D24S8;
    IDirect3DDevice9 *device = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &device) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE) == D3D_OK);

    // What is offered.
    const D3DQUERYTYPE offered[5] = {D3DQUERYTYPE_EVENT, D3DQUERYTYPE_OCCLUSION, D3DQUERYTYPE_TIMESTAMP, D3DQUERYTYPE_TIMESTAMPDISJOINT,
        D3DQUERYTYPE_TIMESTAMPFREQ};
    for (int k = 0; k < 5; k++) EXPECT(device->lpVtbl->CreateQuery(device, offered[k], NULL) == D3D_OK);
    IDirect3DQuery9 *untouched = (IDirect3DQuery9 *)(uintptr_t)0xdeadbeef;
    EXPECT(device->lpVtbl->CreateQuery(device, D3DQUERYTYPE_VCACHE, &untouched) == D3DERR_NOTAVAILABLE && untouched == (IDirect3DQuery9 *)(uintptr_t)0xdeadbeef);

    IDirect3DQuery9 *a = NULL, *b = NULL, *event = NULL;
    EXPECT(device->lpVtbl->CreateQuery(device, D3DQUERYTYPE_OCCLUSION, &a) == D3D_OK && a->lpVtbl->GetDataSize(a) == 4);
    EXPECT(device->lpVtbl->CreateQuery(device, D3DQUERYTYPE_OCCLUSION, &b) == D3D_OK);
    EXPECT(device->lpVtbl->CreateQuery(device, D3DQUERYTYPE_EVENT, &event) == D3D_OK);
    EXPECT(event->lpVtbl->Issue(event, D3DISSUE_BEGIN) == D3DERR_INVALIDCALL);
    EXPECT(a->lpVtbl->Issue(a, 0) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);

    // One quad of 16 pixels.
    DWORD samples = 0;
    EXPECT(a->lpVtbl->Issue(a, D3DISSUE_BEGIN) == D3D_OK);
    if (quad(device, 4, 0.5f)) return 1;
    EXPECT(a->lpVtbl->GetData(a, &samples, sizeof samples, 0) == S_FALSE);
    EXPECT(a->lpVtbl->Issue(a, D3DISSUE_END) == D3D_OK);
    if (result(a, &samples, sizeof samples)) return 1;
    EXPECT(samples == 16);
    // Behind the depth written (0.5 against 0.75): none pass.
    EXPECT(a->lpVtbl->Issue(a, D3DISSUE_BEGIN) == D3D_OK);
    if (quad(device, 4, 0.75f)) return 1;
    EXPECT(a->lpVtbl->Issue(a, D3DISSUE_END) == D3D_OK);
    if (result(a, &samples, sizeof samples)) return 1;
    EXPECT(samples == 0);
    // Across passes (a Clear of the targets begins a new one): 4 + 64.
    EXPECT(a->lpVtbl->Issue(a, D3DISSUE_BEGIN) == D3D_OK);
    if (quad(device, 2, 0.25f)) return 1;
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1, 0) == D3D_OK);
    if (quad(device, SIZE, 0.25f)) return 1;
    EXPECT(a->lpVtbl->Issue(a, D3DISSUE_END) == D3D_OK);
    if (result(a, &samples, sizeof samples)) return 1;
    EXPECT(samples == 68);
    // Overlapping: a counts 4 + 16, b 16 + 64 (depth test off).
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    EXPECT(a->lpVtbl->Issue(a, D3DISSUE_BEGIN) == D3D_OK);
    if (quad(device, 2, 0.5f)) return 1;
    EXPECT(b->lpVtbl->Issue(b, D3DISSUE_BEGIN) == D3D_OK);
    if (quad(device, 4, 0.5f)) return 1;
    EXPECT(a->lpVtbl->Issue(a, D3DISSUE_END) == D3D_OK);
    if (quad(device, SIZE, 0.5f)) return 1;
    EXPECT(b->lpVtbl->Issue(b, D3DISSUE_END) == D3D_OK);
    DWORD both = 0;
    if (result(a, &samples, sizeof samples) || result(b, &both, sizeof both)) return 1;
    EXPECT(samples == 20 && both == 80);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    // An event answers TRUE.
    BOOL done = FALSE;
    EXPECT(event->lpVtbl->Issue(event, D3DISSUE_END) == D3D_OK);
    if (result(event, &done, sizeof done)) return 1;
    EXPECT(done == TRUE);

    // Timestamps.
    IDirect3DQuery9 *t0 = NULL, *t1 = NULL, *frequency = NULL, *disjoint = NULL;
    EXPECT(device->lpVtbl->CreateQuery(device, D3DQUERYTYPE_TIMESTAMP, &t0) == D3D_OK && t0->lpVtbl->GetDataSize(t0) == 8);
    EXPECT(device->lpVtbl->CreateQuery(device, D3DQUERYTYPE_TIMESTAMP, &t1) == D3D_OK);
    EXPECT(device->lpVtbl->CreateQuery(device, D3DQUERYTYPE_TIMESTAMPFREQ, &frequency) == D3D_OK);
    EXPECT(device->lpVtbl->CreateQuery(device, D3DQUERYTYPE_TIMESTAMPDISJOINT, &disjoint) == D3D_OK);
    // Never issued: S_OK, the data 0xdd bytes, as much as asked for up to its size.
    {
        DWORD words[3] = {0xffffffff, 0xffffffff, 0xffffffff};
        EXPECT(t0->lpVtbl->GetData(t0, words, sizeof words[0], D3DGETDATA_FLUSH) == S_OK);
        EXPECT(words[0] == 0xdddddddd && words[1] == 0xffffffff);
        EXPECT(t0->lpVtbl->GetData(t0, words, sizeof words, D3DGETDATA_FLUSH) == S_OK);
        EXPECT(words[1] == 0xdddddddd && words[2] == 0xffffffff);
    }
    EXPECT(disjoint->lpVtbl->Issue(disjoint, D3DISSUE_BEGIN) == D3D_OK);
    // BEGIN on a timestamp query is taken (and does nothing).
    EXPECT(t0->lpVtbl->Issue(t0, D3DISSUE_BEGIN) == D3D_OK);
    EXPECT(t0->lpVtbl->Issue(t0, D3DISSUE_END) == D3D_OK);
    EXPECT(t1->lpVtbl->Issue(t1, D3DISSUE_END) == D3D_OK);
    EXPECT(disjoint->lpVtbl->Issue(disjoint, D3DISSUE_END) == D3D_OK);
    EXPECT(frequency->lpVtbl->Issue(frequency, D3DISSUE_END) == D3D_OK);
    UINT64 first = 0, second = 0, ticks = 0;
    BOOL split = FALSE;
    if (result(t0, &first, sizeof first) || result(t1, &second, sizeof second) || result(frequency, &ticks, sizeof ticks) ||
        result(disjoint, &split, sizeof split)) return 1;
    EXPECT(first != 0 && second >= first && ticks != 0 && split == FALSE);
    // A smaller size takes that many bytes of the data.
    {
        DWORD low[2] = {0xffffffff, 0xffffffff};
        EXPECT(frequency->lpVtbl->GetData(frequency, low, sizeof low[0], D3DGETDATA_FLUSH) == S_OK);
        EXPECT(low[0] == (DWORD)ticks && low[1] == 0xffffffff);
    }

    a->lpVtbl->Release(a);
    b->lpVtbl->Release(b);
    event->lpVtbl->Release(event);
    t0->lpVtbl->Release(t0);
    t1->lpVtbl->Release(t1);
    frequency->lpVtbl->Release(frequency);
    disjoint->lpVtbl->Release(disjoint);
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 queries: ok\n");
    return 0;
}
